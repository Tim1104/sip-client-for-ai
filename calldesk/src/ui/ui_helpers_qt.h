// SPDX-License-Identifier: GPL-3.0-or-later
// Qt UI 公共辅助：字符串/时间/状态文案格式化、动态属性刷新、轻量 ZIP 写入。
#pragma once

#include <QColor>
#include <QList>
#include <QPair>
#include <QString>
#include <QVariant>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"

class QLabel;
class QWidget;

namespace calldesk {
class AppController;
}

namespace calldesk::ui {

QString qs(const std::string& s);
std::string ss(const QString& s);

// 秒 → "mm:ss" 或 "hh:mm:ss"（与核心 format_duration 一致）
QString dur_sec(int seconds);
// 秒（double）→ "mm:ss"
QString ts_mmss(double seconds);
// 毫秒 → "mm:ss"（向下取整）
QString dur_ms(int64_t ms);
// 今天 HH:mm / 昨天 HH:mm / MM-DD HH:mm / YYYY-MM-DD HH:mm
QString fmt_record_time(int64_t ms, int64_t now);
// YYYY-MM-DD
QString fmt_date(int64_t ms);
// YYYY-MM-DD HH:mm
QString fmt_datetime(int64_t ms);
// "HH:MM:SS.mmm"（本地时区）
QString fmt_clock_ms(int64_t ms);
// "12-25"
QString fmt_month_day(int64_t ms);
// 字节数
QString fmt_size(uint64_t bytes);

// 头像首字
QString initials_of(const std::string& name, const std::string& number);
QPair<QColor, QColor> avatar_colors(const std::string& seed);

// 通话结果文案与 chip 样式
QString result_label(const std::string& result);
const char* result_chip_kind(const std::string& result);
QString dir_label(const std::string& direction);  // 呼入 / 呼出
// 方向列富文本（带颜色箭头）
QString dir_html(const std::string& direction, const std::string& result);
// 转写状态文案与 chip 样式
QString transcript_label(const std::string& status);
const char* transcript_chip_kind(const std::string& status);

// 动态属性 + 重新应用样式
void repolish(QWidget* w);
void set_prop(QWidget* w, const char* name, const QVariant& value);
void set_chip(QLabel* l, const QString& text, const char* kind);
void set_visible(QWidget* w, bool on);

// 轻量 ZIP（仅 stored 方式，UTF-8 文件名）用于诊断包等导出
bool write_zip(const QString& path, const QList<QPair<QString, QByteArray>>& entries, QString* error = nullptr);

// 诊断包 sysinfo.json 内容（PRD 7.7.3）：OS/内核/架构/内存/磁盘/网卡（IP 脱敏）/音频设备
calldesk::Json collect_sysinfo(calldesk::AppController& ctrl);

}  // namespace calldesk::ui
