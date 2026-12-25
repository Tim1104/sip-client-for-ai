// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ui_helpers_qt.h"

#include <QDateTime>
#include <QFile>
#include <QStyle>
#include <QWidget>

#include "core/format.h"
#include "core/time_util.h"
#include "ui/ui_kit_qt.h"

namespace calldesk::ui {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QString& s) { return s.toStdString(); }

QString dur_sec(int seconds) {
    if (seconds < 0) seconds = 0;
    return qs(format_duration(seconds));
}

QString ts_mmss(double seconds) {
    if (seconds < 0) seconds = 0;
    int s = static_cast<int>(seconds);
    return dur_sec(s);
}

QString dur_ms(int64_t ms) {
    if (ms < 0) ms = 0;
    return dur_sec(static_cast<int>(ms / 1000));
}

QString fmt_date(int64_t ms) {
    if (ms <= 0) return QStringLiteral("—");
    const std::string s = datetime_local(ms);
    return qs(s.substr(0, 10));
}

QString fmt_datetime(int64_t ms) {
    if (ms <= 0) return QStringLiteral("—");
    return qs(datetime_local(ms));
}

QString fmt_month_day(int64_t ms) {
    const QString d = fmt_datetime(ms);
    return d.size() >= 10 ? d.mid(5, 5) : d;
}

QString fmt_record_time(int64_t ms, int64_t now) {
    if (ms <= 0) return QStringLiteral("—");
    const QString full = fmt_datetime(ms);
    const QString hm = full.size() >= 16 ? full.mid(11, 5) : full;
    const int64_t today = start_of_day_local(now);
    if (ms >= today) return QStringLiteral("今天 ") + hm;
    if (ms >= today - 86400000LL) return QStringLiteral("昨天 ") + hm;
    if (civil_from_ms_local(ms).year == civil_from_ms_local(now).year)
        return fmt_month_day(ms) + QStringLiteral(" ") + hm;
    return full;
}

QString fmt_clock_ms(int64_t ms) {
    if (ms <= 0) return QStringLiteral("--:--:--.---");
    const CivilTime t = civil_from_ms_local(ms);
    const int milli = static_cast<int>(ms % 1000);
    return QStringLiteral("%1:%2:%3.%4")
        .arg(t.hour, 2, 10, QLatin1Char('0'))
        .arg(t.minute, 2, 10, QLatin1Char('0'))
        .arg(t.second, 2, 10, QLatin1Char('0'))
        .arg(milli, 3, 10, QLatin1Char('0'));
}

QString fmt_size(uint64_t bytes) {
    if (bytes >= 1024ULL * 1024 * 1024)
        return QStringLiteral("%1 GB").arg(static_cast<double>(bytes) / (1024.0 * 1024 * 1024), 0, 'f', 1);
    if (bytes >= 1024ULL * 1024)
        return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024), 0, 'f', 1);
    if (bytes >= 1024ULL) return QStringLiteral("%1 KB").arg(bytes / 1024);
    return QStringLiteral("%1 B").arg(bytes);
}

QString initials_of(const std::string& name, const std::string& number) {
    const QString n = qs(name).trimmed();
    if (!n.isEmpty()) return n.left(1).toUpper();
    const QString num = qs(number).trimmed();
    if (!num.isEmpty()) return num.left(1);
    return QStringLiteral("客");
}

QPair<QColor, QColor> avatar_colors(const std::string& seed) {
    static const QPair<QColor, QColor> palette[] = {
        {QColor("#E9F0FD"), QColor("#2E5AAC")}, {QColor("#EAF6EF"), QColor("#18794E")},
        {QColor("#FFF3E3"), QColor("#B25E00")}, {QColor("#F0ECFF"), QColor("#5B39EE")},
        {QColor("#E4F6F4"), QColor("#0A7568")}, {QColor("#FDEBEC"), QColor("#C62828")},
    };
    size_t h = 0;
    for (char c : seed) h = h * 131 + static_cast<unsigned char>(c);
    return palette[h % (sizeof(palette) / sizeof(palette[0]))];
}

QString result_label(const std::string& result) {
    if (result == "ai_done") return QStringLiteral("AI 完成");
    if (result == "answered") return QStringLiteral("已接通");
    if (result == "unanswered") return QStringLiteral("未接听");
    if (result == "missed") return QStringLiteral("未接");
    if (result == "rejected") return QStringLiteral("拒接");
    if (result == "failed") return QStringLiteral("失败");
    if (result == "transferred") return QStringLiteral("已转接");
    return result.empty() ? QStringLiteral("—") : qs(result);
}

const char* result_chip_kind(const std::string& result) {
    if (result == "ai_done") return "purple";
    if (result == "answered") return "green";
    if (result == "transferred") return "blue";
    if (result == "unanswered") return "gray";
    if (result == "missed") return "amber";
    if (result == "rejected") return "red";
    if (result == "failed") return "red";
    return "gray";
}

QString dir_label(const std::string& direction) {
    return direction == "in" ? QStringLiteral("呼入") : QStringLiteral("呼出");
}

QString dir_html(const std::string& direction, const std::string& result) {
    if (direction == "in") {
        if (result == "missed" || result == "rejected")
            return QStringLiteral("<span style='color:#E03131;font-weight:600'>✕ 未接</span>");
        return QStringLiteral("<span style='color:#12A150;font-weight:600'>↙ 呼入</span>");
    }
    return QStringLiteral("<span style='color:#2563EB;font-weight:600'>↗ 呼出</span>");
}

QString transcript_label(const std::string& status) {
    if (status == "done") return QStringLiteral("已转写");
    if (status == "pending") return QStringLiteral("转写中");
    if (status == "processing") return QStringLiteral("转写中");
    if (status == "failed") return QStringLiteral("转写失败");
    return QStringLiteral("未转写");
}

const char* transcript_chip_kind(const std::string& status) {
    if (status == "done") return "green";
    if (status == "pending" || status == "processing") return "amber";
    if (status == "failed") return "red";
    return "gray";
}

void repolish(QWidget* w) {
    if (!w) return;
    if (QStyle* s = w->style()) {
        s->unpolish(w);
        s->polish(w);
    }
    w->update();
}

void set_prop(QWidget* w, const char* name, const QVariant& value) { w->setProperty(name, value); repolish(w); }

void set_chip(QLabel* l, const QString& text, const char* kind) {
    if (!l) return;
    l->setText(text);
    l->setProperty("chip", QString::fromUtf8(kind));
    repolish(l);
    // 文本长度变化后同步最小宽度，避免布局仍按旧文案宽度裁切 chip
    l->setMinimumWidth(0);
    l->setMinimumWidth(l->sizeHint().width());
}

void set_visible(QWidget* w, bool on) {
    if (!w) return;
    if (w->isHidden() == on) w->setVisible(on);
}

// ---------------- ZIP (stored) ----------------

namespace {

uint32_t crc32_of(const QByteArray& data) {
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
    for (int i = 0; i < data.size(); ++i)
        c = table[(c ^ static_cast<unsigned char>(data.at(i))) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void put16(QByteArray& b, uint32_t v) {
    b.append(static_cast<char>(v & 0xFF));
    b.append(static_cast<char>((v >> 8) & 0xFF));
}
void put32(QByteArray& b, uint32_t v) {
    b.append(static_cast<char>(v & 0xFF));
    b.append(static_cast<char>((v >> 8) & 0xFF));
    b.append(static_cast<char>((v >> 16) & 0xFF));
    b.append(static_cast<char>((v >> 24) & 0xFF));
}

}  // namespace

bool write_zip(const QString& path, const QList<QPair<QString, QByteArray>>& entries, QString* error) {
    const QDateTime now = QDateTime::currentDateTime();
    const QDate d = now.date();
    const QTime t = now.time();
    const uint32_t dos_date = static_cast<uint32_t>(((d.year() - 1980) << 9) | (d.month() << 5) | d.day());
    const uint32_t dos_time = static_cast<uint32_t>((t.hour() << 11) | (t.minute() << 5) | (t.second() / 2));

    QByteArray out;
    QByteArray central;
    for (const auto& e : entries) {
        const QByteArray name = e.first.toUtf8();
        const QByteArray& data = e.second;
        const uint32_t crc = crc32_of(data);
        const uint32_t offset = static_cast<uint32_t>(out.size());
        put32(out, 0x04034b50u);
        put16(out, 20);
        put16(out, 0x0800);  // UTF-8 names
        put16(out, 0);
        put16(out, dos_time);
        put16(out, dos_date);
        put32(out, crc);
        put32(out, static_cast<uint32_t>(data.size()));
        put32(out, static_cast<uint32_t>(data.size()));
        put16(out, static_cast<uint32_t>(name.size()));
        put16(out, 0);
        out.append(name);
        out.append(data);

        put32(central, 0x02014b50u);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, 0);
        put16(central, dos_time);
        put16(central, dos_date);
        put32(central, crc);
        put32(central, static_cast<uint32_t>(data.size()));
        put32(central, static_cast<uint32_t>(data.size()));
        put16(central, static_cast<uint32_t>(name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, offset);
        central.append(name);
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

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    if (f.write(out) != out.size()) {
        if (error) *error = f.errorString();
        return false;
    }
    f.close();
    return true;
}

}  // namespace calldesk::ui
