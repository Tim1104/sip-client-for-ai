// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/time_util.h"

#include <chrono>
#include <cstdio>
#include <ctime>

namespace calldesk {
namespace {

CivilTime civil_from_days(int64_t days) {
    // Howard Hinnant 算法（1970-01-01 起的天数）
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    CivilTime out;
    out.year = static_cast<int>(y + (m <= 2 ? 1 : 0));
    out.month = static_cast<int>(m);
    out.day = static_cast<int>(d);
    return out;
}

int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

}  // namespace

Millis SystemClock::now_ms() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

CivilTime civil_from_ms_utc(Millis ms) {
    int64_t ms_day = ms % 86400000LL;
    if (ms_day < 0) ms_day += 86400000LL;
    int64_t days = (ms - ms_day) / 86400000LL;
    CivilTime c = civil_from_days(days);
    c.hour = static_cast<int>(ms_day / 3600000LL);
    c.minute = static_cast<int>((ms_day / 60000LL) % 60);
    c.second = static_cast<int>((ms_day / 1000LL) % 60);
    return c;
}

CivilTime civil_from_ms_local(Millis ms) {
    std::time_t t = static_cast<std::time_t>(ms / 1000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    CivilTime c;
    c.year = tm.tm_year + 1900;
    c.month = tm.tm_mon + 1;
    c.day = tm.tm_mday;
    c.hour = tm.tm_hour;
    c.minute = tm.tm_min;
    c.second = tm.tm_sec;
    return c;
}

Millis ms_from_civil_utc(const CivilTime& t) {
    int64_t days = days_from_civil(t.year, static_cast<unsigned>(t.month),
                                   static_cast<unsigned>(t.day));
    return days * 86400000LL + static_cast<int64_t>(t.hour) * 3600000LL +
           static_cast<int64_t>(t.minute) * 60000LL + static_cast<int64_t>(t.second) * 1000LL;
}

std::string iso8601_utc(Millis ms) {
    int64_t ms_day = ms % 86400000LL;
    if (ms_day < 0) {
        ms_day += 86400000LL;
        ms -= 86400000LL;
    }
    CivilTime c = civil_from_days(ms / 86400000LL);
    c.hour = static_cast<int>(ms_day / 3600000LL);
    c.minute = static_cast<int>((ms_day / 60000LL) % 60);
    c.second = static_cast<int>((ms_day / 1000LL) % 60);
    int milli = static_cast<int>(ms_day % 1000LL);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", c.year, c.month,
                  c.day, c.hour, c.minute, c.second, milli);
    return buf;
}

std::string date_compact(Millis ms, bool local) {
    CivilTime c = local ? civil_from_ms_local(ms) : civil_from_ms_utc(ms);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d", c.year, c.month, c.day);
    return buf;
}

std::string hhmm(Millis ms, bool local) {
    CivilTime c = local ? civil_from_ms_local(ms) : civil_from_ms_utc(ms);
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d%02d", c.hour, c.minute);
    return buf;
}

std::string datetime_local(Millis ms) {
    CivilTime c = civil_from_ms_local(ms);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", c.year, c.month, c.day,
                  c.hour, c.minute, c.second);
    return buf;
}

Millis start_of_day_local(Millis ms) {
    std::time_t t = static_cast<std::time_t>(ms / 1000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    return static_cast<Millis>(std::mktime(&tm)) * 1000LL;
}

Millis add_days(Millis ms, int days) { return ms + static_cast<Millis>(days) * 86400000LL; }

}  // namespace calldesk
