// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics/zip_writer.h"

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace calldesk::diagnostics {
namespace {

uint32_t crc32_of(const std::string& data) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : data) c = table[(c ^ ch) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void put16(std::string& b, uint32_t v) {
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>((v >> 8) & 0xFF));
}
void put32(std::string& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

void dos_datetime(uint32_t* dos_date, uint32_t* dos_time) {
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    *dos_date = static_cast<uint32_t>(((tmv.tm_year + 1900 - 1980) << 9) | ((tmv.tm_mon + 1) << 5) |
                                      tmv.tm_mday);
    *dos_time =
        static_cast<uint32_t>((tmv.tm_hour << 11) | (tmv.tm_min << 5) | (tmv.tm_sec / 2));
}

uint16_t rd16(const std::string& b, size_t off) {
    return static_cast<uint16_t>(static_cast<unsigned char>(b[off]) |
                                 (static_cast<unsigned char>(b[off + 1]) << 8));
}
uint32_t rd32(const std::string& b, size_t off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(static_cast<unsigned char>(b[off + i])) << (8 * i);
    }
    return v;
}

}  // namespace

bool write_zip_file(const std::string& path, const std::vector<ZipEntry>& entries,
                    std::string* error) {
    uint32_t dos_date = 0;
    uint32_t dos_time = 0;
    dos_datetime(&dos_date, &dos_time);

    std::string out;
    std::string central;
    for (const auto& e : entries) {
        const uint32_t crc = crc32_of(e.data);
        const uint32_t offset = static_cast<uint32_t>(out.size());
        put32(out, 0x04034b50u);
        put16(out, 20);
        put16(out, 0x0800);  // UTF-8 文件名
        put16(out, 0);
        put16(out, dos_time);
        put16(out, dos_date);
        put32(out, crc);
        put32(out, static_cast<uint32_t>(e.data.size()));
        put32(out, static_cast<uint32_t>(e.data.size()));
        put16(out, static_cast<uint32_t>(e.name.size()));
        put16(out, 0);
        out.append(e.name);
        out.append(e.data);

        put32(central, 0x02014b50u);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, 0);
        put16(central, dos_time);
        put16(central, dos_date);
        put32(central, crc);
        put32(central, static_cast<uint32_t>(e.data.size()));
        put32(central, static_cast<uint32_t>(e.data.size()));
        put16(central, static_cast<uint32_t>(e.name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, offset);
        central.append(e.name);
    }
    const uint32_t cd_offset = static_cast<uint32_t>(out.size());
    out.append(central);
    put32(out, 0x06054b50u);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint32_t>(entries.size()));
    put16(out, static_cast<uint32_t>(entries.size()));
    put32(out, static_cast<uint32_t>(central.size()));
    put32(out, cd_offset);
    put16(out, 0);

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        if (error) *error = "无法写入文件（权限或磁盘空间不足）";
        return false;
    }
    f.write(out.data(), static_cast<std::streamsize>(out.size()));
    f.close();
    if (!f) {
        if (error) *error = "写入文件失败（磁盘空间不足）";
        return false;
    }
    return true;
}

bool read_zip_file(const std::string& path, std::vector<ZipEntry>* entries, std::string* error) {
    if (entries) entries->clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "无法打开 zip 文件";
        return false;
    }
    std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    size_t pos = 0;
    while (pos + 30 <= buf.size() && rd32(buf, pos) == 0x04034b50u) {
        const uint16_t method = rd16(buf, pos + 8);
        const uint32_t csize = rd32(buf, pos + 18);
        const uint16_t name_len = rd16(buf, pos + 26);
        const uint16_t extra_len = rd16(buf, pos + 28);
        if (method != 0) {
            if (error) *error = "仅支持 store 方式 zip";
            return false;
        }
        const size_t name_off = pos + 30;
        const size_t data_off = name_off + name_len + extra_len;
        if (data_off + csize > buf.size()) {
            if (error) *error = "zip 文件损坏（数据越界）";
            return false;
        }
        ZipEntry e;
        e.name = buf.substr(name_off, name_len);
        e.data = buf.substr(data_off, csize);
        if (entries) entries->push_back(std::move(e));
        pos = data_off + csize;
    }
    if (pos == 0) {
        // 空包：只含 EOCD（PK\x05\x06）
        if (buf.size() >= 22 && rd32(buf, 0) == 0x06054b50u) return true;
        if (error) *error = "zip 文件为空或格式不正确";
        return false;
    }
    return true;
}

}  // namespace calldesk::diagnostics
