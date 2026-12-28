// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ui_helpers_qt.h"

#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>
#include <QStorageInfo>
#include <QStyle>
#include <QCoreApplication>
#include <QSysInfo>
#include <QThread>
#include <QWidget>

#include "app/app_controller.h"
#include "core/format.h"
#include "core/time_util.h"
#include "diagnostics/diag_bundle.h"
#include "diagnostics/zip_writer.h"
#include "ui/ui_kit_qt.h"

#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <fstream>
#endif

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
    if (ms >= today) return QCoreApplication::translate("calldesk", "今天 ") + hm;
    if (ms >= today - 86400000LL) return QCoreApplication::translate("calldesk", "昨天 ") + hm;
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
    return QCoreApplication::translate("calldesk", "客");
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
    if (result == "ai_done") return QCoreApplication::translate("calldesk", "AI 完成");
    if (result == "answered") return QCoreApplication::translate("calldesk", "已接通");
    if (result == "unanswered") return QCoreApplication::translate("calldesk", "未接听");
    if (result == "missed") return QCoreApplication::translate("calldesk", "未接");
    if (result == "rejected") return QCoreApplication::translate("calldesk", "拒接");
    if (result == "failed") return QCoreApplication::translate("calldesk", "失败");
    if (result == "transferred") return QCoreApplication::translate("calldesk", "已转接");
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
    return direction == "in" ? QCoreApplication::translate("calldesk", "呼入") : QCoreApplication::translate("calldesk", "呼出");
}

QString dir_html(const std::string& direction, const std::string& result) {
    if (direction == "in") {
        if (result == "missed" || result == "rejected")
            return QCoreApplication::translate("calldesk", "<span style='color:#E03131;font-weight:600'>✕ 未接</span>");
        return QCoreApplication::translate("calldesk", "<span style='color:#12A150;font-weight:600'>↙ 呼入</span>");
    }
    return QCoreApplication::translate("calldesk", "<span style='color:#2563EB;font-weight:600'>↗ 呼出</span>");
}

QString transcript_label(const std::string& status) {
    if (status == "done") return QCoreApplication::translate("calldesk", "已转写");
    if (status == "pending") return QCoreApplication::translate("calldesk", "转写中");
    if (status == "processing") return QCoreApplication::translate("calldesk", "转写中");
    if (status == "failed") return QCoreApplication::translate("calldesk", "转写失败");
    return QCoreApplication::translate("calldesk", "未转写");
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

bool write_zip(const QString& path, const QList<QPair<QString, QByteArray>>& entries, QString* error) {
    std::vector<diagnostics::ZipEntry> list;
    list.reserve(static_cast<size_t>(entries.size()));
    for (const auto& e : entries) {
        diagnostics::ZipEntry z;
        z.name = e.first.toUtf8().toStdString();
        z.data = e.second.toStdString();
        list.push_back(std::move(z));
    }
    std::string err;
    if (!diagnostics::write_zip_file(path.toUtf8().toStdString(), list, &err)) {
        if (error) *error = QString::fromStdString(err);
        return false;
    }
    return true;
}

Json collect_sysinfo(AppController& ctrl) {
    Json info = Json::object();
    info["os"] = ss(QSysInfo::prettyProductName());
    info["kernel"] = ss(QSysInfo::kernelVersion());
    info["kernel_type"] = ss(QSysInfo::kernelType());
    info["product_type"] = ss(QSysInfo::productType());
    info["cpu_arch"] = ss(QSysInfo::currentCpuArchitecture());
    info["cpu_count"] = QThread::idealThreadCount();

    int64_t mem_mb = 0;
#if defined(__APPLE__)
    int64_t mem_bytes = 0;
    size_t len = sizeof(mem_bytes);
    if (sysctlbyname("hw.memsize", &mem_bytes, &len, nullptr, 0) == 0 && mem_bytes > 0) {
        mem_mb = mem_bytes / (1024 * 1024);
    }
#elif defined(__linux__)
    {
        std::ifstream f("/proc/meminfo");
        std::string key;
        long long kb = 0;
        std::string unit;
        if (f >> key >> kb >> unit && key == "MemTotal:") mem_mb = kb / 1024;
    }
#endif
    if (mem_mb > 0) info["memory_total_mb"] = mem_mb;

    Json disks = Json::array();
    for (const QStorageInfo& st : QStorageInfo::mountedVolumes()) {
        if (!st.isValid() || !st.isReady() || st.bytesTotal() <= 0) continue;
        const QString dev = st.device();
        if (!dev.startsWith(QStringLiteral("/dev/"))) continue;  // 仅物理/块设备（跳过 map/overlay 等）
        Json d = Json::object();
        d["mount"] = ss(st.rootPath());
        d["fs"] = ss(QString::fromUtf8(st.fileSystemType()));
        d["total_mb"] = static_cast<int64_t>(st.bytesTotal() / (1024 * 1024));
        d["free_mb"] = static_cast<int64_t>(st.bytesAvailable() / (1024 * 1024));
        disks.push_back(d);
    }
    info["disks"] = disks;

    Json ifaces = Json::array();
    for (const QNetworkInterface& ni : QNetworkInterface::allInterfaces()) {
        Json it = Json::object();
        it["name"] = ss(ni.name());
        it["up"] = ni.flags().testFlag(QNetworkInterface::IsUp);
        it["loopback"] = ni.flags().testFlag(QNetworkInterface::IsLoopBack);
        Json addrs = Json::array();
        for (const QNetworkAddressEntry& ae : ni.addressEntries()) {
            const QHostAddress ha = ae.ip();
            if (ha.protocol() != QAbstractSocket::IPv4Protocol &&
                ha.protocol() != QAbstractSocket::IPv6Protocol) {
                continue;
            }
            addrs.push_back(Json(diagnostics::mask_ip_for_sysinfo(ss(ha.toString()))));
        }
        it["addresses"] = addrs;
        ifaces.push_back(it);
    }
    info["network_interfaces"] = ifaces;

    Json devs = Json::array();
    for (const auto& d : ctrl.audio_devices()) {
        Json o = Json::object();
        o["id"] = d.id;
        o["name"] = d.name;
        o["input"] = d.has_input;
        o["output"] = d.has_output;
        o["default"] = d.is_default;
        devs.push_back(o);
    }
    info["audio_devices"] = devs;
    return info;
}

}  // namespace calldesk::ui
