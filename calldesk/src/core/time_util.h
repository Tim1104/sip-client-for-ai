// SPDX-License-Identifier: GPL-3.0-or-later
// 时间工具与可注入时钟（状态机/退避测试不依赖真实 sleep）
#pragma once

#include <cstdint>
#include <string>

namespace calldesk {

using Millis = int64_t;

class Clock {
public:
    virtual ~Clock() = default;
    virtual Millis now_ms() const = 0;
};

class SystemClock : public Clock {
public:
    Millis now_ms() const override;
};

// 测试用时钟：时间只在 advance() 时前进
class FakeClock : public Clock {
public:
    explicit FakeClock(Millis start_ms = 1766628000000LL) : now_(start_ms) {}
    Millis now_ms() const override { return now_; }
    void advance(Millis ms) { now_ += ms; }
    void set(Millis ms) { now_ = ms; }

private:
    Millis now_;
};

struct CivilTime {
    int year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
};

CivilTime civil_from_ms_utc(Millis ms);
CivilTime civil_from_ms_local(Millis ms);
Millis ms_from_civil_utc(const CivilTime& t);

// "2026-12-25T01:57:20.000Z"（UTC，毫秒精度）
std::string iso8601_utc(Millis ms);
// "20261225"
std::string date_compact(Millis ms, bool local = true);
// "1042"
std::string hhmm(Millis ms, bool local = true);
// "2026-12-25 10:42:35"
std::string datetime_local(Millis ms);

// 当日 00:00（本地时区）的 epoch ms
Millis start_of_day_local(Millis ms);
// 加 n 天（按 86400s 计，仅用于保留期）
Millis add_days(Millis ms, int days);

}  // namespace calldesk
