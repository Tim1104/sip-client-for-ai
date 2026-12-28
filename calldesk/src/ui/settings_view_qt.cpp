// SPDX-License-Identifier: GPL-3.0-or-later
// 设置：音频设备 / 录音与转写留存 / 弹窗与通知 / 常规与快捷键 / 邮件推送 / 遥测与远程管理 /
// 日志与诊断（含实时控制台、诊断包导出）/ 软件更新
#include <QAbstractButton>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

#include "app/about_info.h"
#include "app/app_controller.h"
#include "core/format.h"
#include "core/paths.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

namespace {

void select_data(QComboBox* cb, const QVariant& data) {
    const int idx = cb->findData(data);
    if (idx >= 0) cb->setCurrentIndex(idx);
}

QFrame* vsep(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setFixedHeight(1);
    f->setStyleSheet(QStringLiteral("background:#F3F6FA; border:none;"));
    return f;
}

QWidget* set_field_lbl(const QString& title, QLabel* desc, QWidget* ctl, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 9, 0, 9);
    h->setSpacing(12);
    auto* tv = new QVBoxLayout();
    tv->setSpacing(2);
    tv->addWidget(label(title, 12, 500, "#31425A", w));
    if (desc) tv->addWidget(desc);
    h->addLayout(tv, 1);
    h->addWidget(ctl, 0, Qt::AlignVCenter);
    return w;
}

QWidget* set_field(const QString& title, const QString& desc, QWidget* ctl, QWidget* parent) {
    QLabel* d = desc.isEmpty() ? nullptr : label(desc, 11, 400, "#8B99AD");
    return set_field_lbl(title, d, ctl, parent);
}

QLabel* card_title(const QString& text, QWidget* parent) {
    return label(text, 13, 600, "#31425A", parent);
}

QComboBox* mini_combo(QWidget* parent, int width = 176) {
    auto* cb = new QComboBox(parent);
    cb->setFixedWidth(width);
    return cb;
}

QFrame* opt_box(const QString& title, const QString& desc, Switch* sw, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("optBox", true);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(12, 10, 12, 10);
    h->setSpacing(14);
    auto* v = new QVBoxLayout();
    v->setSpacing(3);
    v->addWidget(label(title, 12, 600, "#31425A", f));
    auto* d = label(desc, 11, 400, "#8B99AD", f);
    d->setWordWrap(true);
    v->addWidget(d);
    h->addLayout(v, 1);
    h->addWidget(sw, 0, Qt::AlignTop);
    return f;
}

QWidget* form_field(const QString& title, QWidget* input, const QString& hint, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(5);
    v->addWidget(label(title, 11, 500, "#5C6D85", w));
    v->addWidget(input);
    if (!hint.isEmpty()) {
        auto* h = label(hint, 11, 400, "#8B99AD", w);
        h->setWordWrap(true);
        v->addWidget(h);
    }
    return w;
}

QString human_interval(int sec) {
    if (sec >= 60 && sec % 60 == 0) return QCoreApplication::translate("calldesk", "%1 分钟").arg(sec / 60);
    return QCoreApplication::translate("calldesk", "%1 秒").arg(sec);
}

QString upd_err_text(const std::string& code) {
    if (code == "network") return QCoreApplication::translate("calldesk", "网络不可达");
    if (code == "timeout") return QCoreApplication::translate("calldesk", "请求超时");
    if (code == "unauthorized") return QCoreApplication::translate("calldesk", "节点未授权（Token 无效）");
    if (code == "bad-request") return QCoreApplication::translate("calldesk", "请求参数错误");
    if (code == "server-refused") return QCoreApplication::translate("calldesk", "服务端拒绝");
    if (code == "rate-limited") return QCoreApplication::translate("calldesk", "请求过于频繁");
    if (code == "http-5xx") return QCoreApplication::translate("calldesk", "服务端异常");
    if (code == "task-expired") return QCoreApplication::translate("calldesk", "任务已过期");
    if (code == "duplicate-task") return QCoreApplication::translate("calldesk", "重复任务");
    return qs(code);
}

}  // namespace

SettingsView::SettingsView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(22, 20, 22, 16);
    root->setSpacing(16);

    // 前 4 张卡片：两列网格
    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(16);
    build_audio_card(content, grid, 0, 0);
    build_recording_card(content, grid, 1, 0);
    build_notify_card(content, grid, 0, 1);
    build_general_card(content, grid, 1, 1);
    root->addLayout(grid);

    build_mail_card(content, root);
    build_tele_card(content, root);
    build_diag_card(content, root);
    build_upd_card(content, root);

    // 底部安全提示
    auto* foot = label(
        QCoreApplication::translate("calldesk", "账号凭证、遥测 Token 与邮箱授权码保存在系统钥匙串（macOS Keychain / Windows DPAPI / Linux Secret Service）；"
           "录音、转写、诊断日志与 SIP 抓包文件默认仅存储在本机；诊断日志默认保留 7 天。"),
        11, 400, "#8B99AD", content);
    foot->setWordWrap(true);
    root->addWidget(foot);

    scroll->setWidget(content);
    outer->addWidget(scroll);
}

// ============================================================================
// 音频设备
// ============================================================================
void SettingsView::build_audio_card(QWidget* parent, QGridLayout* grid, int col, int row) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 12);
    v->setSpacing(0);
    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "音频设备"), c));
    head->addStretch(1);
    auto* test_btn = btn(QCoreApplication::translate("calldesk", "测试设备"), "link", c);
    test_btn->setFocusPolicy(Qt::NoFocus);
    head->addWidget(test_btn);
    v->addLayout(head);

    mic_ = mini_combo(c);
    speaker_ = mini_combo(c);
    btn_audio_test_ = test_btn;
    ringtone_ = mini_combo(c);
    ringtone_->addItem(QCoreApplication::translate("calldesk", "经典电话铃"), QStringLiteral("classic"));
    ringtone_->addItem(QCoreApplication::translate("calldesk", "轻柔提示音"), QStringLiteral("soft"));
    ringtone_->addItem(QCoreApplication::translate("calldesk", "静音（仅弹窗）"), QStringLiteral("silent"));
    volume_ = new QSlider(Qt::Horizontal, c);
    volume_->setRange(0, 100);
    volume_->setValue(72);
    volume_->setFixedWidth(150);
    volume_label_ = label(QCoreApplication::translate("calldesk", "当前 72%"), 11, 400, "#8B99AD");
    aec_ = new Switch(c);
    ai_ns_ = new Switch(c);

    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "麦克风"), label(QCoreApplication::translate("calldesk", "输入设备 · 用于通话上行与 AI 收音"), 11, 400, "#8B99AD"), mic_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "扬声器"), label(QCoreApplication::translate("calldesk", "输出设备 · 用于通话下行与铃音"), 11, 400, "#8B99AD"), speaker_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "来电铃声"), label(QCoreApplication::translate("calldesk", "试听可点击右侧播放"), 11, 400, "#8B99AD"), ringtone_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "扬声器音量"), volume_label_, volume_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "回声消除（AEC）"), label(QCoreApplication::translate("calldesk", "免提 / 外放场景建议开启"), 11, 400, "#8B99AD"), aec_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "AI 降噪"), label(QCoreApplication::translate("calldesk", "抑制键盘、环境与风扇噪声"), 11, 400, "#8B99AD"), ai_ns_, c));

    grid->addWidget(c, row, col);

    refresh_audio_devices();  // 真实设备枚举（SIP 引擎提供；含系统默认）
    connect(test_btn, &QPushButton::clicked, this, [this]() { on_audio_test_btn(); });
    connect(mic_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("audio.input", Json(ss(mic_->currentData().toString())), "audio");
    });
    connect(speaker_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("audio.output", Json(ss(speaker_->currentData().toString())), "audio");
    });
    connect(ringtone_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("audio.ringtone", Json(ss(ringtone_->currentData().toString())), "audio");
    });
    connect(volume_, &QSlider::valueChanged, this, [this](int val) {
        if (volume_label_) volume_label_->setText(QCoreApplication::translate("calldesk", "当前 %1%").arg(val));
        save_setting("audio.volume", Json(val), "audio");
    });
    connect(aec_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("audio.aec", Json(on), "audio");
    });
    connect(ai_ns_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("audio.ai_ns", Json(on), "audio");
    });
}

// ============================================================================
// 录音与转写留存
// ============================================================================
void SettingsView::build_recording_card(QWidget* parent, QGridLayout* grid, int col, int row) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 12);
    v->setSpacing(0);
    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "录音与转写留存"), c));
    head->addStretch(1);
    head->addWidget(chip(QCoreApplication::translate("calldesk", "合规模块"), "blue", c));
    v->addLayout(head);

    rec_auto_ = new Switch(c);
    rec_format_ = mini_combo(c);
    rec_format_->addItem(QCoreApplication::translate("calldesk", "WAV · 16bit（推荐）"), QStringLiteral("wav16"));
    rec_format_->addItem(QStringLiteral("MP3 · 64kbps"), QStringLiteral("mp3"));
    rec_dir_ = new QLineEdit(c);
    rec_dir_->setReadOnly(true);
    rec_dir_->setFixedWidth(190);
    rec_dir_->setProperty("mono", "true");
    rec_retention_ = mini_combo(c);
    rec_retention_->addItem(QCoreApplication::translate("calldesk", "90 天"), 90);
    rec_retention_->addItem(QCoreApplication::translate("calldesk", "180 天"), 180);
    rec_retention_->addItem(QCoreApplication::translate("calldesk", "365 天"), 365);
    rec_retention_->addItem(QCoreApplication::translate("calldesk", "永久保留"), 0);
    rec_clean_ = new Switch(c);
    rec_mask_ = new Switch(c);

    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "自动录音"), label(QCoreApplication::translate("calldesk", "接通后自动开始录音（内线通话除外）"), 11, 400, "#8B99AD"), rec_auto_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "录音格式"), label(QCoreApplication::translate("calldesk", "WAV 无损，便于二次分析"), 11, 400, "#8B99AD"), rec_format_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "存储位置"), label(QCoreApplication::translate("calldesk", "默认保存在本机用户目录"), 11, 400, "#8B99AD"), rec_dir_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "转写留存天数"), label(QCoreApplication::translate("calldesk", "到期后自动清理转写文本与音频"), 11, 400, "#8B99AD"), rec_retention_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "到期自动清理"), label(QCoreApplication::translate("calldesk", "每天 03:00 执行；可在回收站恢复 7 天"), 11, 400, "#8B99AD"), rec_clean_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "敏感信息脱敏"), label(QCoreApplication::translate("calldesk", "转写文本中的身份证号、银行卡号自动掩码"), 11, 400, "#8B99AD"), rec_mask_, c));

    grid->addWidget(c, row, col);

    connect(rec_auto_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("recording.auto", Json(on), "recording");
        host_->toast(on ? QCoreApplication::translate("calldesk", "已开启自动录音") : QCoreApplication::translate("calldesk", "已关闭自动录音"));
    });
    connect(rec_format_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("recording.format", Json(ss(rec_format_->currentData().toString())), "recording");
    });
    connect(rec_retention_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("recording.retention_days", Json(rec_retention_->currentData().toInt()), "recording");
        const int days = rec_retention_->currentData().toInt();
        host_->toast(days <= 0 ? QCoreApplication::translate("calldesk", "录音与转写将永久保留，不自动清理")
                               : QCoreApplication::translate("calldesk", "转写与录音留存天数已调整为 %1 天").arg(days));
    });
    connect(rec_clean_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("recording.auto_clean", Json(on), "recording");
    });
    connect(rec_mask_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("recording.mask_sensitive", Json(on), "recording");
        host_->toast(on ? QCoreApplication::translate("calldesk", "已开启敏感信息脱敏") : QCoreApplication::translate("calldesk", "已关闭敏感信息脱敏"));
    });
}

// ============================================================================
// 弹窗与通知
// ============================================================================
void SettingsView::build_notify_card(QWidget* parent, QGridLayout* grid, int col, int row) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 12);
    v->setSpacing(0);
    v->addWidget(card_title(QCoreApplication::translate("calldesk", "弹窗与通知"), c));

    notify_popup_ = new Switch(c);
    notify_transcript_ = new Switch(c);
    notify_missed_ = new Switch(c);

    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "来电弹屏"),
                               label(QCoreApplication::translate("calldesk", "来电时弹出客户信息与「AI 接听 / 人工接听」选择"), 11, 400, "#8B99AD"),
                               notify_popup_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "转写完成通知"),
                               label(QCoreApplication::translate("calldesk", "录音转写完成后弹出桌面通知，可一键查看摘要"), 11, 400, "#8B99AD"),
                               notify_transcript_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "未接来电提醒"),
                               label(QCoreApplication::translate("calldesk", "托盘图标显示红点并播放提示音"), 11, 400, "#8B99AD"),
                               notify_missed_, c));
    v->addStretch(1);

    grid->addWidget(c, row, col);

    connect(notify_popup_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("notify.incoming_popup", Json(on), "notify");
    });
    connect(notify_transcript_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("notify.transcript_done", Json(on), "notify");
    });
    connect(notify_missed_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("notify.missed_reminder", Json(on), "notify");
        host_->toast(on ? QCoreApplication::translate("calldesk", "已开启未接来电提醒") : QCoreApplication::translate("calldesk", "已关闭未接来电提醒"));
    });
}

// ============================================================================
// 常规与快捷键
// ============================================================================
void SettingsView::build_general_card(QWidget* parent, QGridLayout* grid, int col, int row) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 12);
    v->setSpacing(0);
    v->addWidget(card_title(QCoreApplication::translate("calldesk", "常规与快捷键"), c));

    gen_launch_ = new Switch(c);
    gen_tray_ = new Switch(c);
    gen_hotkey_ = mini_combo(c);
    gen_hotkey_->addItem(QStringLiteral("F8"), QStringLiteral("F8"));
    gen_hotkey_->addItem(QStringLiteral("Ctrl + Shift + A"), QStringLiteral("Ctrl+Shift+A"));
    gen_hotkey_->addItem(QStringLiteral("Alt + A"), QStringLiteral("Alt+A"));
    gen_hotkey_->addItem(QCoreApplication::translate("calldesk", "不使用快捷键"), QStringLiteral("none"));
    gen_lang_ = mini_combo(c);
    gen_lang_->addItem(QCoreApplication::translate("calldesk", "简体中文"), QStringLiteral("zh-CN"));
    gen_lang_->addItem(QStringLiteral("English"), QStringLiteral("en"));
    gen_appearance_ = mini_combo(c);
    gen_appearance_->addItem(QCoreApplication::translate("calldesk", "跟随系统"), QStringLiteral("system"));
    gen_appearance_->addItem(QCoreApplication::translate("calldesk", "浅色"), QStringLiteral("light"));
    gen_appearance_->addItem(QCoreApplication::translate("calldesk", "深色"), QStringLiteral("dark"));

    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "开机自动启动"),
                               label(QCoreApplication::translate("calldesk", "登录系统后自动运行并注册所有已启用线路"), 11, 400, "#8B99AD"),
                               gen_launch_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "关闭主窗口时最小化到托盘"),
                               label(QCoreApplication::translate("calldesk", "保持来电监听与 AI 接待不中断"), 11, 400, "#8B99AD"),
                               gen_tray_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "接听快捷键"),
                               label(QCoreApplication::translate("calldesk", "全局生效，来电时可快速接听"), 11, 400, "#8B99AD"),
                               gen_hotkey_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "界面语言"),
                               label(QCoreApplication::translate("calldesk", "重启后生效"), 11, 400, "#8B99AD"), gen_lang_, c));
    v->addWidget(vsep(c));
    v->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "外观"),
                               label(QCoreApplication::translate("calldesk", "跟随系统时随系统深浅色切换；当前原型为浅色主题"), 11, 400, "#8B99AD"),
                               gen_appearance_, c));
    v->addStretch(1);

    grid->addWidget(c, row, col);

    connect(gen_launch_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("general.launch_at_login", Json(on), "general");
    });
    connect(gen_tray_, &QAbstractButton::toggled, this, [this](bool on) {
        save_setting("general.minimize_to_tray", Json(on), "general");
    });
    connect(gen_hotkey_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("general.answer_hotkey", Json(ss(gen_hotkey_->currentData().toString())), "general");
    });
    connect(gen_lang_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("general.language", Json(ss(gen_lang_->currentData().toString())), "general");
        host_->toast(QCoreApplication::translate("calldesk", "界面语言已保存，重启后生效"));
    });
    connect(gen_appearance_, &QComboBox::currentIndexChanged, this, [this](int) {
        save_setting("general.appearance", Json(ss(gen_appearance_->currentData().toString())), "general");
    });
}

// ============================================================================
// 通话记录邮件推送
// ============================================================================
void SettingsView::build_mail_card(QWidget* parent, QVBoxLayout* root) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 14);
    v->setSpacing(10);

    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "通话记录邮件推送"), c));
    head->addStretch(1);
    mail_state_ = chip(QCoreApplication::translate("calldesk", "未启用"), "gray", c);
    head->addWidget(mail_state_);
    v->addLayout(head);

    // Hero
    auto* hero = new QFrame(c);
    hero->setProperty("heroBox", true);
    auto* hh = new QHBoxLayout(hero);
    hh->setContentsMargins(14, 11, 14, 11);
    hh->setSpacing(16);
    auto* hv = new QVBoxLayout();
    hv->setSpacing(3);
    hv->addWidget(label(QCoreApplication::translate("calldesk", "启用通话记录邮件推送"), 12, 600, "#263850", hero));
    auto* hd = label(QCoreApplication::translate("calldesk", "开启后，每通电话结束（含转接移出）自动将本次通话记录发送到指定邮箱，便于留档与后续跟进"),
                     11, 400, "#8B99AD", hero);
    hd->setWordWrap(true);
    hv->addWidget(hd);
    hh->addLayout(hv, 1);
    btn_mail_test_ = btn(QCoreApplication::translate("calldesk", "发送测试邮件"), "ghost", hero);
    btn_mail_test_->setFixedHeight(32);
    btn_mail_test_->setFocusPolicy(Qt::NoFocus);
    hh->addWidget(btn_mail_test_);
    mail_on_ = new Switch(hero);
    mail_on_->setToolTip(QCoreApplication::translate("calldesk", "启用通话记录邮件推送"));
    hh->addWidget(mail_on_);
    v->addWidget(hero);

    // 表单
    mail_form_ = new QWidget(c);
    auto* fv = new QVBoxLayout(mail_form_);
    fv->setContentsMargins(0, 0, 0, 0);
    fv->setSpacing(10);
    auto* g = new QGridLayout();
    g->setHorizontalSpacing(30);
    g->setVerticalSpacing(12);

    mail_to_ = new QLineEdit(mail_form_);
    mail_to_->setPlaceholderText(QStringLiteral("name@example.com"));
    mail_from_ = new QLineEdit(mail_form_);
    mail_smtp_ = new QLineEdit(mail_form_);
    mail_smtp_->setProperty("mono", "true");
    mail_port_ = new QComboBox(mail_form_);
    mail_port_->addItem(QCoreApplication::translate("calldesk", "465 · SSL/TLS（推荐）"), 465);
    mail_port_->addItem(QStringLiteral("587 · STARTTLS"), 587);
    mail_port_->addItem(QCoreApplication::translate("calldesk", "25 · 不加密"), 25);
    mail_pass_ = new QLineEdit(mail_form_);
    mail_pass_->setEchoMode(QLineEdit::Password);
    mail_pass_->setMaxLength(128);
    mail_content_ = new QComboBox(mail_form_);
    mail_content_->addItem(QCoreApplication::translate("calldesk", "通话记录摘要（推荐）"), QStringLiteral("summary"));
    mail_content_->addItem(QCoreApplication::translate("calldesk", "摘要 + 转写全文"), QStringLiteral("summary_transcript"));
    mail_content_->addItem(QCoreApplication::translate("calldesk", "摘要 + 转写 + 录音附件"), QStringLiteral("summary_transcript_recording"));
    mail_retry_ = new QComboBox(mail_form_);
    mail_retry_->addItem(QCoreApplication::translate("calldesk", "自动重试 2 次（间隔 1 分钟）"), QStringLiteral("2x1m"));
    mail_retry_->addItem(QCoreApplication::translate("calldesk", "不重试，记录失败日志"), QStringLiteral("none"));

    g->addWidget(form_field(QCoreApplication::translate("calldesk", "收件邮箱"), mail_to_,
                            QCoreApplication::translate("calldesk", "多个收件人用英文逗号分隔；每通电话结束后自动发送一份通话记录"), mail_form_),
                 0, 0, 1, 2);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "发件邮箱"), mail_from_, QString(), mail_form_), 1, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "SMTP 服务器"), mail_smtp_, QString(), mail_form_), 1, 1);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "SMTP 端口与加密"), mail_port_, QString(), mail_form_), 2, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "邮箱授权码 / 密码"), mail_pass_,
                            QCoreApplication::translate("calldesk", "保存在系统钥匙串，仅用于 SMTP 发信"), mail_form_),
                 2, 1);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "邮件内容"), mail_content_, QString(), mail_form_), 3, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "发送失败处理"), mail_retry_, QString(), mail_form_), 3, 1);
    g->setColumnStretch(0, 1);
    g->setColumnStretch(1, 1);
    fv->addLayout(g);

    auto* meta = new QHBoxLayout();
    meta->setSpacing(12);
    auto add_meta = [&](const QString& k, QLabel*& out) {
        auto* colw = new QWidget(mail_form_);
        auto* cv = new QVBoxLayout(colw);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(2);
        cv->addWidget(label(k, 10, 400, "#8494AA", colw));
        out = label(QStringLiteral("—"), 12, 500, "#2C3D55", colw);
        cv->addWidget(out);
        meta->addWidget(colw, 1);
    };
    add_meta(QCoreApplication::translate("calldesk", "上次发送"), mail_last_);
    add_meta(QCoreApplication::translate("calldesk", "今日已发送"), mail_today_);
    add_meta(QCoreApplication::translate("calldesk", "发送状态"), mail_status_);
    mail_status_->setWordWrap(true);
    fv->addLayout(meta);
    v->addWidget(mail_form_);

    root->addWidget(c);

    // 信号
    connect(mail_on_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_mail_) return;
        save_setting("mail.enabled", Json(on), "mail");
        host_->toast(on ? QCoreApplication::translate("calldesk", "已启用通话记录邮件推送") : QCoreApplication::translate("calldesk", "已停用通话记录邮件推送"));
        refresh_mail();
        host_->refresh_all();
    });
    connect(mail_to_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_mail_) return;
        const QString raw = mail_to_->text().trimmed();
        const auto list = mail::parse_recipients(ss(raw));
        bool ok = !list.empty();
        for (const auto& r : list) {
            if (!mail::is_valid_email(r)) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            host_->toast(QCoreApplication::translate("calldesk", "收件邮箱格式不正确，请检查后重试"), true);
            mail_to_->setText(qs(ctrl_->settings().get_string("mail.to", "")));
            return;
        }
        if (ss(raw) != ctrl_->settings().get_string("mail.to", "")) {
            save_setting("mail.to", Json(ss(raw)), "mail");
        }
    });
    connect(mail_from_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_mail_) return;
        const std::string from = ss(mail_from_->text().trimmed());
        if (!mail::is_valid_email(from)) {
            host_->toast(QCoreApplication::translate("calldesk", "发件邮箱格式不正确，请检查后重试"), true);
            mail_from_->setText(qs(ctrl_->settings().get_string("mail.from", "")));
            return;
        }
        if (from != ctrl_->settings().get_string("mail.from", "")) {
            save_setting("mail.from", Json(from), "mail");
        }
    });
    connect(mail_smtp_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_mail_) return;
        const std::string host = ss(mail_smtp_->text().trimmed());
        if (host.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "请填写 SMTP 服务器地址"), true);
            mail_smtp_->setText(qs(ctrl_->settings().get_string("mail.smtp_host", "")));
            return;
        }
        if (host != ctrl_->settings().get_string("mail.smtp_host", "")) {
            save_setting("mail.smtp_host", Json(host), "mail");
        }
    });
    connect(mail_port_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_mail_) return;
        const int port = mail_port_->currentData().toInt();
        const std::string tls = port == 465 ? "ssl" : (port == 587 ? "starttls" : "plain");
        save_setting("mail.smtp_port", Json(port), "mail");
        save_setting("mail.smtp_tls", Json(tls), "mail");
    });
    connect(mail_pass_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_mail_) return;
        const QString pw = mail_pass_->text();
        if (pw.isEmpty()) return;
        const std::string key = keychain_key_from_ref(
            ctrl_->settings().get_string("mail.pass_ref", SettingsStore::kMailPassRef));
        std::string err;
        const bool ok = ctrl_->keychain().set(key, ss(pw));
        (void)err;
        if (!ok) {
            host_->toast(QCoreApplication::translate("calldesk", "邮箱授权码保存失败：系统钥匙串不可用"), true);
            return;
        }
        mail_pass_->clear();
        mail_pass_->setPlaceholderText(QCoreApplication::translate("calldesk", "已保存，输入以修改"));
        host_->toast(QCoreApplication::translate("calldesk", "邮箱授权码已保存到系统钥匙串"));
    });
    connect(mail_content_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_mail_) return;
        save_setting("mail.content", Json(ss(mail_content_->currentData().toString())), "mail");
    });
    connect(mail_retry_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_mail_) return;
        save_setting("mail.retry", Json(ss(mail_retry_->currentData().toString())), "mail");
    });
    connect(btn_mail_test_, &QPushButton::clicked, this, [this]() {
        if (ctrl_->mail().test_mail_busy()) return;
        const auto cfg = mail::MailConfig::load(ctrl_->settings());
        if (!cfg.enabled) {
            host_->toast(QCoreApplication::translate("calldesk", "请先启用通话记录邮件推送"), true);
            return;
        }
        std::string line_status = QCoreApplication::translate("calldesk", "线路未注册").toStdString();
        for (const auto& a : ctrl_->accounts().list_all()) {
            if (a.enabled && ctrl_->sip().is_registered(a.id)) {
                line_status = QCoreApplication::translate("calldesk", "线路已注册").toStdString();
                break;
            }
        }
        const int64_t now = QDateTime::currentMSecsSinceEpoch();
        const std::string node_name = ctrl_->settings().get_string("telemetry.node_label", "CallDesk AI");
        const mail::MailSendResult r = ctrl_->mail().send_test_mail(node_name, line_status, now);
        if (r.ok) {
            const QString to = cfg.to.empty() ? QCoreApplication::translate("calldesk", "收件人") : qs(cfg.to.front());
            host_->toast(QCoreApplication::translate("calldesk", "测试邮件已发送至 %1").arg(to));
        } else {
            const QString why = r.error_text.empty() ? qs(r.error_code) : qs(r.error_text);
            host_->toast(QCoreApplication::translate("calldesk", "测试邮件发送失败：%1").arg(why), true);
        }
        refresh_mail();
    });
}

void SettingsView::refresh_mail() {
    SettingsStore& s = ctrl_->settings();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const bool enabled = s.get_bool("mail.enabled", false);
    loading_mail_ = true;
    mail_on_->set_checked_silent(enabled);
    mail_form_->setEnabled(enabled);
    btn_mail_test_->setEnabled(enabled && !ctrl_->mail().test_mail_busy());
    set_chip(mail_state_, enabled ? QCoreApplication::translate("calldesk", "已启用") : QCoreApplication::translate("calldesk", "未启用"), enabled ? "green" : "gray");
    set_prop(mail_form_, "dim", !enabled);

    if (!mail_to_->hasFocus()) mail_to_->setText(qs(s.get_string("mail.to", "")));
    if (!mail_from_->hasFocus()) mail_from_->setText(qs(s.get_string("mail.from", "")));
    if (!mail_smtp_->hasFocus()) mail_smtp_->setText(qs(s.get_string("mail.smtp_host", "")));
    select_data(mail_port_, s.get_int("mail.smtp_port", 465));
    select_data(mail_content_, qs(s.get_string("mail.content", "summary")));
    select_data(mail_retry_, qs(s.get_string("mail.retry", "2x1m")));
    std::string pw;
    ctrl_->keychain().get(keychain_key_from_ref(s.get_string("mail.pass_ref", SettingsStore::kMailPassRef)), pw);
    mail_pass_->setPlaceholderText(pw.empty() ? QCoreApplication::translate("calldesk", "邮箱授权码 / 密码")
                                              : QCoreApplication::translate("calldesk", "已保存，输入以修改"));
    loading_mail_ = false;

    const mail::MailStats st = ctrl_->mail().stats(now);
    if (st.last_send_at > 0) {
        QString t = fmt_record_time(st.last_send_at, now);
        if (st.last_send_kind == "test") t += QCoreApplication::translate("calldesk", "（测试邮件）");
        mail_last_->setText(t);
    } else {
        mail_last_->setText(QStringLiteral("—"));
    }
    mail_today_->setText(QCoreApplication::translate("calldesk", "今日已发送 %1 封").arg(st.today_sent));
    if (!st.last_error.empty()) {
        mail_status_->setText(QCoreApplication::translate("calldesk", "发送失败：%1").arg(qs(st.last_error)));
    } else if (st.pending + st.waiting > 0) {
        mail_status_->setText(QCoreApplication::translate("calldesk", "待发送 %1 封").arg(st.pending + st.waiting));
    } else if (st.failed > 0) {
        mail_status_->setText(QCoreApplication::translate("calldesk", "有 %1 封发送失败").arg(st.failed));
    } else {
        mail_status_->setText(enabled ? QCoreApplication::translate("calldesk", "运行正常") : QStringLiteral("—"));
    }
}

// ============================================================================
// 遥测与远程管理
// ============================================================================
void SettingsView::build_tele_card(QWidget* parent, QVBoxLayout* root) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 14);
    v->setSpacing(10);

    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "遥测与远程管理"), c));
    head->addStretch(1);
    tele_state_ = chip(QCoreApplication::translate("calldesk", "未启用"), "gray", c);
    head->addWidget(tele_state_);
    v->addLayout(head);

    auto* hero = new QFrame(c);
    hero->setProperty("heroBox", true);
    auto* hh = new QHBoxLayout(hero);
    hh->setContentsMargins(14, 11, 14, 11);
    hh->setSpacing(16);
    auto* hv = new QVBoxLayout();
    hv->setSpacing(3);
    hv->addWidget(label(QCoreApplication::translate("calldesk", "启用遥测与远程管理"), 12, 600, "#263850", hero));
    auto* hd = label(QCoreApplication::translate("calldesk", "开启后客户端通过出站 HTTPS 向平台上报节点心跳与通话记录（call.record）、拉取远端配置并领取更新任务；无需入站端口，无需改动 PBX"),
                     11, 400, "#8B99AD", hero);
    hd->setWordWrap(true);
    hv->addWidget(hd);
    hh->addLayout(hv, 1);
    btn_tele_report_ = btn(QCoreApplication::translate("calldesk", "立即上报"), "ghost", hero);
    btn_tele_report_->setFixedHeight(32);
    btn_tele_report_->setFocusPolicy(Qt::NoFocus);
    hh->addWidget(btn_tele_report_);
    tele_on_ = new Switch(hero);
    tele_on_->setToolTip(QCoreApplication::translate("calldesk", "启用遥测与远程管理"));
    hh->addWidget(tele_on_);
    v->addWidget(hero);

    tele_form_ = new QWidget(c);
    auto* fv = new QVBoxLayout(tele_form_);
    fv->setContentsMargins(0, 0, 0, 0);
    fv->setSpacing(10);
    auto* g = new QGridLayout();
    g->setHorizontalSpacing(30);
    g->setVerticalSpacing(12);

    tele_url_ = new QLineEdit(tele_form_);
    tele_url_->setProperty("mono", "true");
    tele_token_ = new QLineEdit(tele_form_);
    tele_token_->setEchoMode(QLineEdit::Password);
    tele_token_->setMaxLength(256);
    tele_token_->setProperty("mono", "true");
    tele_interval_ = new QComboBox(tele_form_);
    tele_interval_->addItem(QCoreApplication::translate("calldesk", "30 秒（默认）"), 30);
    tele_interval_->addItem(QCoreApplication::translate("calldesk", "60 秒"), 60);
    tele_interval_->addItem(QCoreApplication::translate("calldesk", "2 分钟"), 120);
    tele_interval_->addItem(QCoreApplication::translate("calldesk", "5 分钟"), 300);
    tele_report_interval_ = new QComboBox(tele_form_);
    tele_report_interval_->addItem(QCoreApplication::translate("calldesk", "30 秒"), 30);
    tele_report_interval_->addItem(QCoreApplication::translate("calldesk", "60 秒（默认）"), 60);
    tele_report_interval_->addItem(QCoreApplication::translate("calldesk", "2 分钟"), 120);
    tele_report_interval_->addItem(QCoreApplication::translate("calldesk", "5 分钟"), 300);
    tele_node_ = new QLineEdit(tele_form_);
    tele_instance_ = new QLineEdit(tele_form_);
    tele_instance_->setReadOnly(true);
    tele_instance_->setProperty("mono", "true");

    g->addWidget(form_field(QCoreApplication::translate("calldesk", "Relay 基础地址"), tele_url_,
                            QCoreApplication::translate("calldesk", "只填基础地址，客户端自动拼接 /heartbeat、/events、/manifest、/updates；仅允许 HTTPS（本机回环可用 HTTP），不跟随重定向"),
                            tele_form_),
                 0, 0, 1, 2);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "节点令牌（Node Token）"), tele_token_,
                            QCoreApplication::translate("calldesk", "平台创建节点时一次性下发并保存在系统钥匙串；请求头 Authorization: Bearer <节点令牌>（与 AI 的 API Key 是不同凭证）"),
                            tele_form_),
                 1, 0, 1, 2);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "心跳间隔"), tele_interval_,
                            QCoreApplication::translate("calldesk", "心跳响应返回 manifest_version；失败按 5/10/20…300 秒退避并叠加 ±20% 抖动，401/403 也不停止重试"),
                            tele_form_),
                 2, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "事件上报间隔"), tele_report_interval_,
                            QCoreApplication::translate("calldesk", "通话结束后批量投递 call.record（至少一次，遵守 Retry-After）；outbox 保留 30 天，积压 5 万条淘汰最旧"),
                            tele_form_),
                 2, 1);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "节点名称"), tele_node_,
                            QCoreApplication::translate("calldesk", "仅本机显示用，不会随遥测上报（平台侧节点名由管理员维护）"), tele_form_),
                 3, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "实例 ID（instance_id）"), tele_instance_,
                            QCoreApplication::translate("calldesk", "首次启用时本机生成并持久化，用于多实例 outbox 合并与幂等去重；清空本地数据后会变化"),
                            tele_form_),
                 3, 1);
    g->setColumnStretch(0, 1);
    g->setColumnStretch(1, 1);
    fv->addLayout(g);

    // 选项
    tele_report_version_ = new Switch(tele_form_);
    tele_remote_cfg_ = new Switch(tele_form_);
    tele_remote_upd_ = new Switch(tele_form_);
    tele_report_quality_ = new Switch(tele_form_);
    auto* og = new QGridLayout();
    og->setHorizontalSpacing(10);
    og->setVerticalSpacing(10);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "上报版本与节点状态"),
                          QCoreApplication::translate("calldesk", "心跳上报当前版本、运行时长与在线状态；启动与状态变化时投递 deployment.state 事件（当前 v%1 · build %2）")
                              .arg(qs(build_info().version), qs(build_info().build)),
                          tele_report_version_, tele_form_),
                  0, 0);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "应用远端配置 manifest"),
                          QCoreApplication::translate("calldesk", "心跳返回新 manifest_version 时拉取并整份应用（settings 19 键 + relay 3 键）；非法整份拒绝，缺失键回到基线"),
                          tele_remote_cfg_, tele_form_),
                  0, 1);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "接受平台下发的更新任务"),
                          QCoreApplication::translate("calldesk", "轮询 /updates 领取任务：先回报 accepted → 下载并校验 size/sha256 → 通话排空后安装，失败自动回滚"),
                          tele_remote_upd_, tele_form_),
                  1, 0);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "上报通话记录（call.record）"),
                          QCoreApplication::translate("calldesk", "上报结果、结束原因、转接触发、AI 延迟、对话轮次、工具计数与媒体统计；不上传录音与转写文本，含来电号码与 SIP Call-ID"),
                          tele_report_quality_, tele_form_),
                  1, 1);
    og->setColumnStretch(0, 1);
    og->setColumnStretch(1, 1);
    fv->addLayout(og);

    // 状态行
    auto* meta = new QHBoxLayout();
    meta->setSpacing(12);
    auto add_meta = [&](const QString& k, QLabel*& out) {
        auto* colw = new QWidget(tele_form_);
        auto* cv = new QVBoxLayout(colw);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(2);
        cv->addWidget(label(k, 10, 400, "#8494AA", colw));
        out = label(QStringLiteral("—"), 12, 500, "#2C3D55", colw);
        cv->addWidget(out);
        meta->addWidget(colw, 1);
    };
    add_meta(QCoreApplication::translate("calldesk", "上次心跳"), tele_last_beat_);
    add_meta(QCoreApplication::translate("calldesk", "Relay 延迟"), tele_latency_);
    add_meta(QCoreApplication::translate("calldesk", "远端配置版本"), tele_cfg_ver_);
    fv->addLayout(meta);
    tele_outbox_ = label(QCoreApplication::translate("calldesk", "outbox：0 条待投递 · 已丢弃 0 条"), 11, 400, "#8B99AD", tele_form_);
    tele_outbox_->setWordWrap(true);
    fv->addWidget(tele_outbox_);
    v->addWidget(tele_form_);

    root->addWidget(c);

    // 信号
    connect(tele_on_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_tele_) return;
        save_setting("telemetry.enabled", Json(on), "telemetry");
        host_->toast(on ? QCoreApplication::translate("calldesk", "已启用遥测与远程管理") : QCoreApplication::translate("calldesk", "已停用遥测与远程管理"));
        refresh_tele();
        host_->refresh_all();
    });
    connect(tele_url_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_tele_) return;
        const std::string url = ss(tele_url_->text().trimmed());
        const rules::Validation v = rules::validate_telemetry_url(url);
        if (!v.ok) {
            host_->toast(qs(v.message.empty() ? QCoreApplication::translate("calldesk", "Relay 基础地址格式不正确").toStdString() : v.message), true);
            tele_url_->setText(qs(ctrl_->settings().get_string("telemetry.relay_base_url", "")));
            return;
        }
        if (url != ctrl_->settings().get_string("telemetry.relay_base_url", "")) {
            save_setting("telemetry.relay_base_url", Json(url), "telemetry");
            host_->toast(QCoreApplication::translate("calldesk", "Relay 基础地址已更新，遥测链路已重启"));
        }
    });
    connect(tele_token_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_tele_) return;
        const QString tok = tele_token_->text().trimmed();
        if (tok.isEmpty()) return;
        const std::string key = keychain_key_from_ref(
            ctrl_->settings().get_string("telemetry.node_token_ref", SettingsStore::kTeleTokenRef));
        std::string err;
        const bool ok = ctrl_->keychain().set(key, ss(tok));
        (void)err;
        if (!ok) {
            host_->toast(QCoreApplication::translate("calldesk", "节点令牌保存失败：系统钥匙串不可用"), true);
            return;
        }
        tele_token_->clear();
        tele_token_->setPlaceholderText(QCoreApplication::translate("calldesk", "已保存，输入以修改"));
        host_->toast(QCoreApplication::translate("calldesk", "节点令牌已保存到系统钥匙串"));
        save_setting("telemetry.enabled", ctrl_->settings().get_bool("telemetry.enabled", false), "telemetry");
    });
    connect(tele_interval_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_tele_) return;
        const int sec = tele_interval_->currentData().toInt();
        save_setting("telemetry.heartbeat_interval_sec", Json(sec), "telemetry");
        host_->toast(QCoreApplication::translate("calldesk", "心跳间隔已调整为 %1").arg(human_interval(sec)));
        refresh_tele();
    });
    connect(tele_report_interval_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_tele_) return;
        const int sec = tele_report_interval_->currentData().toInt();
        save_setting("telemetry.report_interval_sec", Json(sec), "telemetry");
        host_->toast(QCoreApplication::translate("calldesk", "事件上报间隔已调整为 %1").arg(human_interval(sec)));
        refresh_tele();
    });
    connect(tele_node_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_tele_) return;
        const std::string label_text = ss(tele_node_->text().trimmed());
        if (label_text != ctrl_->settings().get_string("telemetry.node_label", "")) {
            save_setting("telemetry.node_label", Json(label_text), "telemetry");
        }
    });
    auto wire_tele_switch = [this](Switch* sw, const char* key) {
        connect(sw, &QAbstractButton::toggled, this, [this, key](bool on) {
            if (loading_tele_) return;
            save_setting(key, Json(on), "telemetry");
        });
    };
    wire_tele_switch(tele_report_version_, "telemetry.report_version");
    wire_tele_switch(tele_remote_cfg_, "telemetry.accept_remote_config");
    wire_tele_switch(tele_remote_upd_, "telemetry.allow_remote_update");
    wire_tele_switch(tele_report_quality_, "telemetry.report_quality");
    connect(btn_tele_report_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_->settings().get_bool("telemetry.enabled", false)) {
            host_->toast(QCoreApplication::translate("calldesk", "请先启用遥测与远程管理"), true);
            return;
        }
        host_->toast(QCoreApplication::translate("calldesk", "正在上报节点心跳并投递待发事件…"));
        bool authorized = true;
        const bool ok = ctrl_->telemetry_report_now(&authorized);
        const int64_t now = QDateTime::currentMSecsSinceEpoch();
        const telemetry::RelayStats st = ctrl_->relay().stats(now);
        if (ok) {
            const int active = ctrl_->calls().has_active_call() ? 1 : 0;
            const QString cfg = st.applied_manifest_version > 0
                                    ? QCoreApplication::translate("calldesk", "已应用配置 v%1").arg(st.applied_manifest_version)
                                    : QCoreApplication::translate("calldesk", "暂无远端配置");
            host_->toast(QCoreApplication::translate("calldesk", "上报成功：v%1 · %2 路通话中 · %3").arg(qs(build_info().version)).arg(active).arg(cfg));
        } else if (!authorized || st.heartbeat_error == "unauthorized") {
            host_->toast(QCoreApplication::translate("calldesk", "授权失败（节点未启用或 Token 无效）"), true);
        } else if (st.heartbeat_error == "timeout") {
            host_->toast(QCoreApplication::translate("calldesk", "上报失败：请求超时（timeout）"), true);
        } else {
            host_->toast(QCoreApplication::translate("calldesk", "上报失败：网络不可达（%1）").arg(qs(st.heartbeat_error.empty() ? std::string("network") : st.heartbeat_error)), true);
        }
        refresh_tele();
    });
}

void SettingsView::refresh_tele() {
    SettingsStore& s = ctrl_->settings();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const bool enabled = s.get_bool("telemetry.enabled", false);
    loading_tele_ = true;
    tele_on_->set_checked_silent(enabled);
    if (!tele_url_->hasFocus()) tele_url_->setText(qs(s.get_string("telemetry.relay_base_url", "")));
    std::string tok;
    ctrl_->keychain().get(keychain_key_from_ref(s.get_string("telemetry.node_token_ref", SettingsStore::kTeleTokenRef)), tok);
    tele_token_->setPlaceholderText(tok.empty() ? QCoreApplication::translate("calldesk", "输入节点令牌（sipn_…）")
                                                : QCoreApplication::translate("calldesk", "已保存，输入以修改"));
    select_data(tele_interval_, s.get_int("telemetry.heartbeat_interval_sec", 30));
    select_data(tele_report_interval_, s.get_int("telemetry.report_interval_sec", 60));
    if (!tele_node_->hasFocus()) tele_node_->setText(qs(s.get_string("telemetry.node_label", "")));
    tele_report_version_->set_checked_silent(s.get_bool("telemetry.report_version", true));
    tele_remote_cfg_->set_checked_silent(s.get_bool("telemetry.accept_remote_config", true));
    tele_remote_upd_->set_checked_silent(s.get_bool("telemetry.allow_remote_update", true));
    tele_report_quality_->set_checked_silent(s.get_bool("telemetry.report_quality", true));
    loading_tele_ = false;

    const telemetry::RelayStats st = ctrl_->relay().stats(now);
    tele_instance_->setText(st.instance_id.empty() ? QCoreApplication::translate("calldesk", "首次启用时生成") : qs(st.instance_id));
    tele_instance_->setToolTip(qs(st.instance_id));
    set_prop(tele_form_, "dim", !enabled);

    const std::string err = !st.heartbeat_error.empty() ? st.heartbeat_error : st.events_error;
    if (!enabled) {
        set_chip(tele_state_, QCoreApplication::translate("calldesk", "未启用"), "gray");
    } else if (err == "unauthorized") {
        set_chip(tele_state_, QCoreApplication::translate("calldesk", "授权失败"), "red");
    } else if (!err.empty()) {
        set_chip(tele_state_, QCoreApplication::translate("calldesk", "网关不可达"), "amber");
    } else {
        set_chip(tele_state_, QCoreApplication::translate("calldesk", "运行中"), "green");
    }
    tele_last_beat_->setText(st.last_heartbeat_success_at > 0
                                 ? fmt_record_time(st.last_heartbeat_success_at, now) + QCoreApplication::translate("calldesk", " · 成功")
                                 : QStringLiteral("—"));
    tele_latency_->setText(QStringLiteral("—"));
    if (st.rejected_manifest_version >= 0 && st.applied_manifest_version <= 0) {
        QString t = QCoreApplication::translate("calldesk", "v%1 已拒绝").arg(st.rejected_manifest_version);
        if (!st.manifest_error.empty()) t += QStringLiteral(" · %1").arg(qs(st.manifest_error));
        tele_cfg_ver_->setText(t);
    } else if (st.rejected_manifest_version >= 0) {
        QString t = QCoreApplication::translate("calldesk", "v%1 · 已应用").arg(st.applied_manifest_version);
        t += QCoreApplication::translate("calldesk", "（v%1 已拒绝）").arg(st.rejected_manifest_version);
        tele_cfg_ver_->setText(t);
    } else if (st.applied_manifest_version > 0) {
        tele_cfg_ver_->setText(QCoreApplication::translate("calldesk", "v%1 · 已应用").arg(st.applied_manifest_version));
    } else {
        tele_cfg_ver_->setText(QStringLiteral("—"));
    }
    QString outbox = QCoreApplication::translate("calldesk", "outbox：%1 条待投递").arg(st.pending);
    if (st.pending > 0) outbox += QCoreApplication::translate("calldesk", " · 最早 %1 秒前").arg(static_cast<int>(st.oldest_pending_age_s));
    outbox += QCoreApplication::translate("calldesk", " · 已丢弃 %1 条").arg(st.dropped);
    const QString last_err = err.empty() ? QCoreApplication::translate("calldesk", "无") : qs(err);
    outbox += QCoreApplication::translate("calldesk", " · 最近错误：%1").arg(last_err);
    tele_outbox_->setText(outbox);
}

// ============================================================================
// 日志与诊断
// ============================================================================
void SettingsView::build_diag_card(QWidget* parent, QVBoxLayout* root) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 14);
    v->setSpacing(10);

    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "日志与诊断"), c));
    head->addStretch(1);
    diag_state_ = chip(QCoreApplication::translate("calldesk", "未开启"), "gray", c);
    head->addWidget(diag_state_);
    btn_diag_open_ = btn(QCoreApplication::translate("calldesk", "打开日志目录"), "ghost", c);
    btn_diag_open_->setFixedHeight(32);
    btn_diag_open_->setFocusPolicy(Qt::NoFocus);
    head->addWidget(btn_diag_open_);
    btn_diag_export_ = btn(QCoreApplication::translate("calldesk", "导出诊断包"), "ghost", c);
    btn_diag_export_->setFixedHeight(32);
    btn_diag_export_->setFocusPolicy(Qt::NoFocus);
    head->addWidget(btn_diag_export_);
    v->addLayout(head);

    // 两个采集开关
    diag_sip_ = new Switch(c);
    diag_debug_ = new Switch(c);
    auto* og = new QGridLayout();
    og->setHorizontalSpacing(10);
    og->setVerticalSpacing(10);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "SIP UDP 通讯日志（抓包）"),
                          QCoreApplication::translate("calldesk", "监听当前线路的 SIP UDP 端口，保存原始请求 / 响应报文（REGISTER、INVITE、BYE、SIP 错误码等），生成 sip-*.pcap 可用 Wireshark 打开；仅保存在本机"),
                          diag_sip_, c),
                  0, 0);
    og->addWidget(opt_box(QCoreApplication::translate("calldesk", "调试日志"),
                          QCoreApplication::translate("calldesk", "记录 SIP 信令交互、RTP 媒体统计、AI WebSocket 通讯、音频与转写过程及界面异常，按模块与级别写入日志文件，便于通话故障时按时间线定位"),
                          diag_debug_, c),
                  0, 1);
    og->setColumnStretch(0, 1);
    og->setColumnStretch(1, 1);
    v->addLayout(og);

    diag_form_ = new QWidget(c);
    auto* fv = new QVBoxLayout(diag_form_);
    fv->setContentsMargins(0, 0, 0, 0);
    fv->setSpacing(10);
    auto* g = new QGridLayout();
    g->setHorizontalSpacing(14);
    g->setVerticalSpacing(11);

    diag_level_ = new QComboBox(diag_form_);
    diag_level_->addItem(QCoreApplication::translate("calldesk", "错误（Error）"), QStringLiteral("error"));
    diag_level_->addItem(QCoreApplication::translate("calldesk", "警告（Warn）"), QStringLiteral("warn"));
    diag_level_->addItem(QCoreApplication::translate("calldesk", "信息（Info）"), QStringLiteral("info"));
    diag_level_->addItem(QCoreApplication::translate("calldesk", "调试（Debug · 排查推荐）"), QStringLiteral("debug"));
    diag_level_->addItem(QCoreApplication::translate("calldesk", "详细追踪（Trace · 仅短时抓取）"), QStringLiteral("trace"));
    diag_nic_ = new QComboBox(diag_form_);
    diag_nic_->addItem(QCoreApplication::translate("calldesk", "自动 · 跟随当前 SIP 线路"), QStringLiteral("auto"));
    diag_nic_->addItem(QCoreApplication::translate("calldesk", "全部接口"), QStringLiteral("all"));
    diag_nic_->addItem(QCoreApplication::translate("calldesk", "指定本机地址 127.0.0.1"), QStringLiteral("127.0.0.1"));
    diag_size_ = new QComboBox(diag_form_);
    diag_size_->addItem(QStringLiteral("20 MB"), 20);
    diag_size_->addItem(QCoreApplication::translate("calldesk", "50 MB（推荐）"), 50);
    diag_size_->addItem(QStringLiteral("100 MB"), 100);
    diag_size_->addItem(QStringLiteral("200 MB"), 200);
    diag_dir_ = new QLineEdit(diag_form_);
    diag_dir_->setProperty("mono", "true");
    diag_keep_ = new QComboBox(diag_form_);
    diag_keep_->addItem(QCoreApplication::translate("calldesk", "3 天"), 3);
    diag_keep_->addItem(QCoreApplication::translate("calldesk", "7 天（推荐）"), 7);
    diag_keep_->addItem(QCoreApplication::translate("calldesk", "14 天"), 14);
    diag_keep_->addItem(QCoreApplication::translate("calldesk", "30 天"), 30);

    g->addWidget(form_field(QCoreApplication::translate("calldesk", "调试日志级别"), diag_level_, QString(), diag_form_), 0, 0);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "抓包网卡 / 接口"), diag_nic_, QString(), diag_form_), 0, 1);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "单文件上限"), diag_size_, QString(), diag_form_), 0, 2);
    auto* dir_field = form_field(QCoreApplication::translate("calldesk", "日志目录"), diag_dir_,
                                 QCoreApplication::translate("calldesk", "Windows 默认 %AppData%\\CallDesk AI\\logs · macOS ~/Library/Logs/CallDesk AI · Linux ~/.local/share/calldesk/logs"),
                                 diag_form_);
    g->addWidget(dir_field, 1, 0, 1, 2);
    g->addWidget(form_field(QCoreApplication::translate("calldesk", "日志保留"), diag_keep_, QString(), diag_form_), 1, 2);

    // 模块
    auto* mod_wrap = new QWidget(diag_form_);
    auto* mv = new QVBoxLayout(mod_wrap);
    mv->setContentsMargins(0, 0, 0, 0);
    mv->setSpacing(5);
    mv->addWidget(label(QCoreApplication::translate("calldesk", "调试日志模块"), 11, 500, "#5C6D85", mod_wrap));
    auto* mh = new QHBoxLayout();
    mh->setSpacing(6);
    struct Md {
        const char* key;
        const char* label;
    };
    static const Md mds[6] = {{"sip", QT_TRANSLATE_NOOP("calldesk", "SIP 信令与注册")}, {"udp", QT_TRANSLATE_NOOP("calldesk", "SIP UDP 报文")}, {"rtp", QT_TRANSLATE_NOOP("calldesk", "RTP 媒体与编解码")},
                              {"ai", QT_TRANSLATE_NOOP("calldesk", "AI WebSocket 通讯")}, {"asr", QT_TRANSLATE_NOOP("calldesk", "音频与转写")}, {"ui", QT_TRANSLATE_NOOP("calldesk", "界面与系统")}};
    for (int i = 0; i < 6; ++i) {
        auto* b = new QPushButton(tr(mds[i].label), mod_wrap);
        b->setProperty("kind", "chip");
        b->setProperty("modKey", QString::fromUtf8(mds[i].key));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(28);
        mh->addWidget(b);
        diag_modules_.append(b);
    }
    mh->addStretch(1);
    mv->addLayout(mh);
    g->addWidget(mod_wrap, 2, 0, 1, 3);
    g->setColumnStretch(0, 1);
    g->setColumnStretch(1, 1);
    g->setColumnStretch(2, 1);
    fv->addLayout(g);

    // 选项
    diag_redact_ = new Switch(diag_form_);
    diag_incident_ = new Switch(diag_form_);
    auto* og2 = new QGridLayout();
    og2->setHorizontalSpacing(10);
    og2->setVerticalSpacing(10);
    og2->addWidget(opt_box(QCoreApplication::translate("calldesk", "敏感信息脱敏"),
                           QCoreApplication::translate("calldesk", "日志中对 Authorization、Token、邮箱授权码与号码中间四位做掩码"),
                           diag_redact_, diag_form_),
                   0, 0);
    og2->addWidget(opt_box(QCoreApplication::translate("calldesk", "通话异常自动保留"),
                           QCoreApplication::translate("calldesk", "呼入失败、注册中断、AI 连接超时等异常时，自动保留该时段前 30 秒至后 2 分钟的日志"),
                           diag_incident_, diag_form_),
                   0, 1);
    og2->setColumnStretch(0, 1);
    og2->setColumnStretch(1, 1);
    fv->addLayout(og2);

    // 状态行
    auto* meta = new QHBoxLayout();
    meta->setSpacing(12);
    auto add_meta = [&](const QString& k, QLabel*& out) {
        auto* colw = new QWidget(diag_form_);
        auto* cv = new QVBoxLayout(colw);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(2);
        cv->addWidget(label(k, 10, 400, "#8494AA", colw));
        out = label(QStringLiteral("—"), 12, 500, "#2C3D55", colw);
        cv->addWidget(out);
        meta->addWidget(colw, 1);
    };
    add_meta(QCoreApplication::translate("calldesk", "当前日志文件"), diag_file_);
    add_meta(QCoreApplication::translate("calldesk", "抓包文件"), diag_pcap_);
    add_meta(QCoreApplication::translate("calldesk", "最近异常"), diag_last_err_);
    fv->addLayout(meta);
    v->addWidget(diag_form_);

    // 控制台
    auto* console_head = new QHBoxLayout();
    console_head->setSpacing(10);
    auto* segw = new QFrame(c);
    segw->setProperty("segwrap", true);
    auto* sh = new QHBoxLayout(segw);
    sh->setContentsMargins(3, 3, 3, 3);
    sh->setSpacing(2);
    diag_tab_debug_ = btn(QCoreApplication::translate("calldesk", "调试日志"), "seg", segw);
    diag_tab_sip_ = btn(QCoreApplication::translate("calldesk", "SIP UDP 报文"), "seg", segw);
    for (auto* t : {diag_tab_debug_, diag_tab_sip_}) {
        t->setCheckable(true);
        t->setAutoExclusive(true);
        t->setFocusPolicy(Qt::NoFocus);
        t->setFixedHeight(27);
        sh->addWidget(t);
    }
    diag_tab_debug_->setChecked(true);
    console_head->addWidget(segw);
    console_head->addStretch(1);
    diag_log_meta_ = label(QCoreApplication::translate("calldesk", "未采集"), 10, 400, "#8494AA", c);
    console_head->addWidget(diag_log_meta_);
    auto* clear_btn = btn(QCoreApplication::translate("calldesk", "清空显示"), "ghost", c);
    clear_btn->setFixedHeight(30);
    clear_btn->setFocusPolicy(Qt::NoFocus);
    console_head->addWidget(clear_btn);
    v->addLayout(console_head);

    diag_log_box_ = new QPlainTextEdit(c);
    diag_log_box_->setObjectName("console");
    diag_log_box_->setReadOnly(true);
    diag_log_box_->setFixedHeight(200);
    diag_log_box_->setLineWrapMode(QPlainTextEdit::NoWrap);
    diag_log_box_->setPlainText(QCoreApplication::translate("calldesk", "调试日志未开启。\n开启上方「调试日志」后，SIP 信令、RTP 媒体、AI WebSocket、音频与转写等日志会实时显示在这里。"));
    v->addWidget(diag_log_box_);

    root->addWidget(c);

    // ---------------- 信号 ----------------
    auto apply_collect = [this]() {
        if (loading_diag_) return;
        const bool sip_on = diag_sip_->isChecked();
        const bool dbg_on = diag_debug_->isChecked();
        std::string err;
        if (!ctrl_->settings().set("diag.sip_capture", Json(sip_on), &err) ||
            !ctrl_->settings().set("diag.debug_log", Json(dbg_on), &err)) {
            host_->toast(QCoreApplication::translate("calldesk", "保存设置失败：%1").arg(qs(err)), true);
            return;
        }
        ctrl_->on_settings_changed("diag");  // 打开/关闭抓包由控制器按 diag 配置统一处理
        if (sip_on && !ctrl_->pcap().is_open()) {
            host_->toast(QCoreApplication::translate("calldesk", "开启 SIP UDP 抓包失败：无法写入抓包目录，请检查日志目录权限"), true);
        }
        diag_cleared_ = false;
        if (sip_on && dbg_on) {
            host_->toast(QCoreApplication::translate("calldesk", "已开启 SIP UDP 抓包 + 调试日志：SIP 信令 · AI 通讯 · 音频转写开始记录"));
        } else if (sip_on) {
            host_->toast(QCoreApplication::translate("calldesk", "已开启 SIP UDP 抓包，原始报文写入 sip-YYYYMMDD-HHMM.pcap"));
        } else if (dbg_on) {
            host_->toast(QCoreApplication::translate("calldesk", "已开启调试日志"));
        } else {
            host_->toast(QCoreApplication::translate("calldesk", "日志采集已关闭，已停止写入"));
        }
        refresh_diag();
        host_->refresh_all();
    };
    connect(diag_sip_, &QAbstractButton::toggled, this, [apply_collect](bool) { apply_collect(); });
    connect(diag_debug_, &QAbstractButton::toggled, this, [apply_collect](bool) { apply_collect(); });

    connect(btn_diag_open_, &QPushButton::clicked, this, [this]() {
        std::string dir = ctrl_->diag().config().dir;
        if (dir.empty()) dir = ctrl_->paths().logs_dir;
        QDir().mkpath(qs(dir));
        host_->open_path(qs(dir));
    });
    connect(btn_diag_export_, &QPushButton::clicked, this, [this]() { export_diag_bundle(); });

    connect(diag_level_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_diag_) return;
        const std::string lv = ss(diag_level_->currentData().toString());
        save_setting("diag.level", Json(lv), "diag");
        host_->toast(QCoreApplication::translate("calldesk", "调试日志级别已调整为 %1").arg(diag_level_->currentText()));
    });
    connect(diag_nic_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_diag_) return;
        save_setting("diag.nic", Json(ss(diag_nic_->currentData().toString())), "diag");
    });
    connect(diag_size_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_diag_) return;
        save_setting("diag.max_file_mb", Json(diag_size_->currentData().toInt()), "diag");
    });
    connect(diag_dir_, &QLineEdit::editingFinished, this, [this]() {
        if (loading_diag_) return;
        const std::string dir = ss(diag_dir_->text().trimmed());
        if (dir != ctrl_->settings().get_string("diag.dir", "")) {
            save_setting("diag.dir", Json(dir), "diag");
            host_->toast(QCoreApplication::translate("calldesk", "日志目录已更新，新日志将写入新目录"));
            refresh_diag();
        }
    });
    connect(diag_keep_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_diag_) return;
        save_setting("diag.keep_days", Json(diag_keep_->currentData().toInt()), "diag");
    });
    for (QPushButton* b : diag_modules_) {
        connect(b, &QPushButton::clicked, this, [this, b]() {
            if (loading_diag_) return;
            bool any = false;
            for (QPushButton* x : diag_modules_) {
                if (x->isChecked()) any = true;
            }
            if (!any) {
                b->setChecked(true);
                host_->toast(QCoreApplication::translate("calldesk", "至少保留一个日志模块"), true);
                return;
            }
            save_diag_modules();
        });
    }
    connect(diag_redact_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_diag_) return;
        save_setting("diag.redact", Json(on), "diag");
    });
    connect(diag_incident_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_diag_) return;
        save_setting("diag.auto_keep_incident", Json(on), "diag");
    });
    connect(diag_tab_debug_, &QPushButton::clicked, this, [this]() {
        diag_console_mode_ = QStringLiteral("debug");
        diag_cleared_ = false;
        diag_log_box_->clear();
        append_console_lines();
    });
    connect(diag_tab_sip_, &QPushButton::clicked, this, [this]() {
        diag_console_mode_ = QStringLiteral("sip");
        diag_cleared_ = false;
        diag_log_box_->clear();
        append_console_lines();
    });
    connect(clear_btn, &QPushButton::clicked, this, [this]() {
        const bool dbg_on = ctrl_->settings().get_bool("diag.debug_log", false);
        const bool sip_on = ctrl_->settings().get_bool("diag.sip_capture", false);
        if (diag_console_mode_ == QLatin1String("debug") && !dbg_on) {
            host_->toast(QCoreApplication::translate("calldesk", "当前未开启调试日志采集，无可清空内容"), true);
            return;
        }
        if (diag_console_mode_ == QLatin1String("sip") && !sip_on) {
            host_->toast(QCoreApplication::translate("calldesk", "当前未开启 SIP UDP 抓包，无可清空内容"), true);
            return;
        }
        diag_cleared_ = true;
        diag_console_lines_ = ctrl_->diag().recent_entries(2000).size();
        append_console_lines();
    });
}

void SettingsView::save_diag_modules() {
    Json arr = Json::array();
    for (QPushButton* b : diag_modules_) {
        if (b->isChecked()) arr.push_back(ss(b->property("modKey").toString()));
    }
    save_setting("diag.modules", arr, "diag");
}

void SettingsView::export_diag_bundle() {
    SettingsStore& s = ctrl_->settings();
    const bool sip_on = s.get_bool("diag.sip_capture", false);
    const bool dbg_on = s.get_bool("diag.debug_log", false);
    if (!sip_on && !dbg_on) {
        host_->toast(QCoreApplication::translate("calldesk", "请先开启 SIP UDP 通讯日志或调试日志，再导出诊断包"), true);
        return;
    }
    diagnostics::BundleRequest req;
    req.reason = "manual";
    req.sysinfo = collect_sysinfo(*ctrl_);
    const diagnostics::BundleResult res = ctrl_->export_diag_bundle(req);
    if (!res.ok) {
        host_->toast(QCoreApplication::translate("calldesk", "导出诊断包失败：%1")
                         .arg(res.error.empty() ? QCoreApplication::translate("calldesk", "写入文件失败") : qs(res.error)),
                     true);
        return;
    }
    const QString dir = qs(ctrl_->diag_dir());
    const QString log_part = res.log_bytes > 0
                                 ? QCoreApplication::translate("calldesk", "调试日志 %1").arg(fmt_size(res.log_bytes))
                                 : QCoreApplication::translate("calldesk", "调试日志 0 B");
    host_->toast(QCoreApplication::translate("calldesk", "诊断包已生成：%1（%2 · SIP 抓包 %3 个 · 系统信息）")
                     .arg(qs(res.zip_name), log_part)
                     .arg(res.pcap_files));
    host_->open_path(QDir(dir).absolutePath());
}

void SettingsView::append_console_lines() {
    if (!diag_log_box_) return;
    const bool dbg_on = ctrl_->settings().get_bool("diag.debug_log", false);
    const bool sip_on = ctrl_->settings().get_bool("diag.sip_capture", false);
    const bool debug_mode = diag_console_mode_ != QLatin1String("sip");
    const QString cfg_dir = qs(ctrl_->diag().config().dir.empty() ? ctrl_->paths().logs_dir : ctrl_->diag().config().dir);

    if (debug_mode && !dbg_on) {
        diag_log_meta_->setText(QCoreApplication::translate("calldesk", "未采集"));
        const QString text = QCoreApplication::translate("calldesk", "调试日志未开启。\n开启上方「调试日志」后，SIP 信令、RTP 媒体、AI WebSocket、音频与转写等日志会实时显示在这里。");
        if (diag_log_box_->toPlainText() != text) diag_log_box_->setPlainText(text);
        return;
    }
    if (!debug_mode && !sip_on) {
        diag_log_meta_->setText(QCoreApplication::translate("calldesk", "未采集"));
        const QString text = QCoreApplication::translate("calldesk", "SIP UDP 抓包未开启。\n开启上方「SIP UDP 通讯日志（抓包）」后，原始报文写入 sip-YYYYMMDD-HHMM.pcap（可用 Wireshark 打开），此处显示抓包期间记录的 SIP 信令摘要。");
        if (diag_log_box_->toPlainText() != text) diag_log_box_->setPlainText(text);
        return;
    }

    const auto all = ctrl_->diag().recent_entries(2000);
    size_t base = 0;
    if (diag_cleared_) {
        if (all.size() >= diag_console_lines_) {
            base = diag_console_lines_;
        } else {
            diag_cleared_ = false;
        }
    } else if (all.size() > 200) {
        base = all.size() - 200;
    }

    QString text;
    int shown = 0;
    for (size_t i = base; i < all.size(); ++i) {
        const auto& e = all[i];
        if (!debug_mode && e.module != "udp" && e.module != "sip") continue;
        text += qs(ctrl_->diag().format_entry(e)) + QStringLiteral("\n");
        ++shown;
    }

    if (debug_mode) {
        if (shown == 0) {
            if (diag_cleared_) {
                diag_log_meta_->setText(QCoreApplication::translate("calldesk", "显示已清空"));
                text = QCoreApplication::translate("calldesk", "显示已清空 · 新日志将继续实时追加");
            } else {
                const QString path = qs(ctrl_->diag().current_log_path());
                if (path.isEmpty()) {
                    diag_log_meta_->setText(QCoreApplication::translate("calldesk", "等待首条日志写入"));
                    text = QCoreApplication::translate("calldesk", "等待日志输出…（新日志将实时追加，文件：%1/calldesk-YYYYMMDD.log）").arg(cfg_dir);
                } else {
                    const QFileInfo fi(path);
                    diag_log_meta_->setText(QCoreApplication::translate("calldesk", "%1 · 实时追加 · 等待新日志").arg(fi.fileName()));
                    text = QCoreApplication::translate("calldesk", "等待日志输出…（新日志将实时追加到 %1）").arg(fi.fileName());
                }
            }
        } else {
            const QString path = qs(ctrl_->diag().current_log_path());
            const QString fname = path.isEmpty() ? QStringLiteral("calldesk-YYYYMMDD.log") : QFileInfo(path).fileName();
            diag_log_meta_->setText(QCoreApplication::translate("calldesk", "%1 · 实时追加 · %2 行").arg(fname).arg(shown));
        }
    } else {
        const QString path = qs(ctrl_->pcap().current_path());
        if (path.isEmpty()) {
            diag_log_meta_->setText(QCoreApplication::translate("calldesk", "等待首个 SIP 报文…"));
            text = QCoreApplication::translate("calldesk", "抓包中：等待 SIP 报文…（原始报文写入 %1/sip-YYYYMMDD-HHMM.pcap）").arg(cfg_dir);
        } else {
            const QFileInfo fi(path);
            diag_log_meta_->setText(QCoreApplication::translate("calldesk", "%1 · 实时抓包 · %2 条").arg(fi.fileName()).arg(shown));
            if (shown == 0) {
                text = QCoreApplication::translate("calldesk", "抓包中：等待 SIP 报文…（原始报文写入 %1，可用 Wireshark 打开）").arg(path);
            }
        }
    }

    if (diag_log_box_->toPlainText() != text) {
        diag_log_box_->setPlainText(text);
    }
    diag_log_box_->moveCursor(QTextCursor::End);
}

void SettingsView::refresh_diag() {
    SettingsStore& s = ctrl_->settings();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const diagnostics::DiagConfig cfg = ctrl_->diag().config();
    const bool sip_on = s.get_bool("diag.sip_capture", false);
    const bool dbg_on = s.get_bool("diag.debug_log", false);

    loading_diag_ = true;
    diag_sip_->set_checked_silent(sip_on);
    diag_debug_->set_checked_silent(dbg_on);
    select_data(diag_level_, qs(cfg.level));
    select_data(diag_nic_, qs(cfg.nic));
    select_data(diag_size_, cfg.size_mb);
    select_data(diag_keep_, cfg.keep_days);
    if (!diag_dir_->hasFocus()) {
        diag_dir_->setText(qs(cfg.dir.empty() ? ctrl_->paths().logs_dir : cfg.dir));
    }
    const std::string mods_raw = s.get_string("diag.modules", "");
    for (QPushButton* b : diag_modules_) {
        const std::string k = ss(b->property("modKey").toString());
        b->setChecked(cfg.modules.count(k) > 0);
    }
    diag_redact_->set_checked_silent(cfg.redact);
    diag_incident_->set_checked_silent(cfg.incident_keep);
    loading_diag_ = false;

    if (!sip_on && !dbg_on) {
        set_chip(diag_state_, QCoreApplication::translate("calldesk", "未开启"), "gray");
    } else if (sip_on && dbg_on) {
        set_chip(diag_state_, QCoreApplication::translate("calldesk", "抓包 + 调试采集中"), "green");
    } else if (sip_on) {
        set_chip(diag_state_, QCoreApplication::translate("calldesk", "SIP 抓包中"), "green");
    } else {
        set_chip(diag_state_, QCoreApplication::translate("calldesk", "调试日志采集中"), "green");
    }
    diag_form_->setEnabled(sip_on || dbg_on);

    diag_tab_debug_->setEnabled(dbg_on);
    diag_tab_sip_->setEnabled(sip_on);
    if (diag_console_mode_ == QLatin1String("debug") && !dbg_on && sip_on) {
        diag_console_mode_ = QStringLiteral("sip");
        diag_cleared_ = false;
    } else if (diag_console_mode_ == QLatin1String("sip") && !sip_on && dbg_on) {
        diag_console_mode_ = QStringLiteral("debug");
        diag_cleared_ = false;
    }
    {
        QSignalBlocker b1(diag_tab_debug_);
        QSignalBlocker b2(diag_tab_sip_);
        diag_tab_debug_->setChecked(diag_console_mode_ == QLatin1String("debug"));
        diag_tab_sip_->setChecked(diag_console_mode_ == QLatin1String("sip"));
    }

    // 当前日志文件
    if (dbg_on) {
        const QString path = qs(ctrl_->diag().current_log_path());
        if (path.isEmpty()) {
            diag_file_->setText(QCoreApplication::translate("calldesk", "等待首条日志写入"));
        } else {
            const QFileInfo fi(path);
            diag_file_->setText(QStringLiteral("%1 · %2").arg(fi.fileName(), fmt_size(static_cast<uint64_t>(std::max<qint64>(0, fi.size())))));
        }
    } else {
        diag_file_->setText(QCoreApplication::translate("calldesk", "未开启"));
    }
    // 抓包文件
    {
        const QString path = qs(ctrl_->pcap().current_path());
        if (path.isEmpty() && !ctrl_->pcap().is_open()) {
            diag_pcap_->setText(QCoreApplication::translate("calldesk", "未开启"));
        } else {
            const QString name = path.isEmpty() ? QStringLiteral("sip-*.pcap") : QFileInfo(path).fileName();
            diag_pcap_->setText(QCoreApplication::translate("calldesk", "%1 · %2 个").arg(name).arg(ctrl_->pcap().files_created()));
        }
    }
    // 最近异常
    {
        const auto recent = ctrl_->diag().recent_entries(300);
        QString last;
        for (auto it = recent.rbegin(); it != recent.rend(); ++it) {
            if (it->level == diagnostics::LogLevel::Error) {
                QString msg = qs(it->message);
                if (msg.size() > 48) msg = msg.left(48) + QStringLiteral("…");
                last = fmt_record_time(it->ts_ms, now) + QStringLiteral(" · ") + msg;
                break;
            }
        }
        diag_last_err_->setText(last.isEmpty() ? QCoreApplication::translate("calldesk", "无") : last);
    }
    append_console_lines();
}

// ============================================================================
// 软件更新
// ============================================================================
void SettingsView::build_upd_card(QWidget* parent, QVBoxLayout* root) {
    auto* c = card(parent);
    auto* v = new QVBoxLayout(c);
    v->setContentsMargins(18, 15, 18, 14);
    v->setSpacing(10);

    auto* head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(card_title(QCoreApplication::translate("calldesk", "软件更新"), c));
    head->addStretch(1);
    upd_state_ = chip(QCoreApplication::translate("calldesk", "已是最新版本"), "green", c);
    head->addWidget(upd_state_);
    v->addLayout(head);

    upd_current_ = label(QStringLiteral("CallDesk AI Desktop · %1").arg(qs(version_display())), 11, 400, "#8B99AD");
    btn_check_update_ = btn(QCoreApplication::translate("calldesk", "检查更新"), "ghost", c);
    btn_check_update_->setFixedHeight(32);
    btn_check_update_->setFocusPolicy(Qt::NoFocus);
    upd_auto_ = new Switch(c);
    upd_auto_install_ = new Switch(c);
    upd_freq_ = mini_combo(c, 190);
    upd_freq_->addItem(QCoreApplication::translate("calldesk", "每天一次（推荐）"), QStringLiteral("daily"));
    upd_freq_->addItem(QCoreApplication::translate("calldesk", "每 6 小时"), QStringLiteral("6h"));
    upd_freq_->addItem(QCoreApplication::translate("calldesk", "每周一次"), QStringLiteral("weekly"));
    upd_freq_->addItem(QCoreApplication::translate("calldesk", "仅启动时检查"), QStringLiteral("on_start"));
    upd_channel_ = mini_combo(c, 190);
    upd_channel_->addItem(QCoreApplication::translate("calldesk", "稳定版（推荐）"), QStringLiteral("stable"));
    upd_channel_->addItem(QCoreApplication::translate("calldesk", "候选版（抢先体验）"), QStringLiteral("candidate"));
    upd_channel_->addItem(QCoreApplication::translate("calldesk", "固定版本（不自动升级）"), QStringLiteral("pinned"));
    upd_install_mode_ = mini_combo(c, 190);
    upd_install_mode_->addItem(QCoreApplication::translate("calldesk", "静默安装，下次启动生效"), QStringLiteral("silent_next_launch"));
    upd_install_mode_->addItem(QCoreApplication::translate("calldesk", "下载完成后提示安装"), QStringLiteral("prompt"));
    upd_install_mode_->addItem(QCoreApplication::translate("calldesk", "仅提示新版本，手动更新"), QStringLiteral("notify_only"));
    upd_last_ = label(QCoreApplication::translate("calldesk", "上次检查：—"), 11, 400, "#8B99AD");
    upd_last_->setWordWrap(true);

    auto* g = new QGridLayout();
    g->setHorizontalSpacing(30);
    g->setVerticalSpacing(2);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "当前版本"), upd_current_, btn_check_update_, c), 0, 0);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "自动检查更新"),
                               label(QCoreApplication::translate("calldesk", "后台定时检查新版本，不中断通话与来电监听"), 11, 400, "#8B99AD"),
                               upd_auto_, c),
                 0, 1);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "检查频率"), upd_last_, upd_freq_, c), 1, 0);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "更新通道"),
                               label(QCoreApplication::translate("calldesk", "稳定版经过完整回归验证，推荐生产使用"), 11, 400, "#8B99AD"),
                               upd_channel_, c),
                 1, 1);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "发现新版本自动更新"),
                               label(QCoreApplication::translate("calldesk", "自动下载并安装更新包；通话中暂停，结束后继续"), 11, 400, "#8B99AD"),
                               upd_auto_install_, c),
                 2, 0);
    g->addWidget(set_field_lbl(QCoreApplication::translate("calldesk", "自动更新安装方式"),
                               label(QCoreApplication::translate("calldesk", "安装完成后在下次启动时生效"), 11, 400, "#8B99AD"),
                               upd_install_mode_, c),
                 2, 1);
    g->setColumnStretch(0, 1);
    g->setColumnStretch(1, 1);
    v->addLayout(g);

    root->addWidget(c);

    // 信号
    connect(btn_check_update_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_->updater()) {
            host_->toast(QCoreApplication::translate("calldesk", "更新器不可用"), true);
            return;
        }
        const int64_t now = QDateTime::currentMSecsSinceEpoch();
        ctrl_->updater()->check_now(now);
        const updater::UpdateStats st = ctrl_->updater()->stats(now);
        if (!st.last_error.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "检查更新失败：%1").arg(upd_err_text(st.last_error)), true);
        } else if (!st.state.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "已领取更新任务：目标版本 v%1").arg(qs(st.target_version)));
        } else {
            const QString channel = ctrl_->settings().get_string("updater.channel", "stable") == "candidate"
                                        ? QCoreApplication::translate("calldesk", "候选版")
                                        : (ctrl_->settings().get_string("updater.channel", "stable") == "pinned"
                                               ? QCoreApplication::translate("calldesk", "固定版本")
                                               : QCoreApplication::translate("calldesk", "稳定版"));
            host_->toast(QCoreApplication::translate("calldesk", "检查完成：当前已是最新版本（v%1 · %2）").arg(qs(build_info().version), channel));
        }
        refresh_upd();
        host_->refresh_all();
    });
    connect(upd_auto_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_upd_) return;
        save_setting("updater.auto_check", Json(on), "updater");
    });
    connect(upd_freq_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_upd_) return;
        save_setting("updater.frequency", Json(ss(upd_freq_->currentData().toString())), "updater");
    });
    connect(upd_channel_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_upd_) return;
        save_setting("updater.channel", Json(ss(upd_channel_->currentData().toString())), "updater");
    });
    connect(upd_auto_install_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_upd_) return;
        save_setting("updater.auto_install", Json(on), "updater");
    });
    connect(upd_install_mode_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_upd_) return;
        save_setting("updater.install_mode", Json(ss(upd_install_mode_->currentData().toString())), "updater");
    });
}

void SettingsView::refresh_upd() {
    SettingsStore& s = ctrl_->settings();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    loading_upd_ = true;
    upd_auto_->set_checked_silent(s.get_bool("updater.auto_check", true));
    select_data(upd_freq_, qs(s.get_string("updater.frequency", "daily")));
    select_data(upd_channel_, qs(s.get_string("updater.channel", "stable")));
    upd_auto_install_->set_checked_silent(s.get_bool("updater.auto_install", true));
    select_data(upd_install_mode_, qs(s.get_string("updater.install_mode", "silent_next_launch")));
    loading_upd_ = false;

    upd_current_->setText(QStringLiteral("CallDesk AI Desktop · %1").arg(qs(version_display())));

    if (!ctrl_->updater()) {
        set_chip(upd_state_, QCoreApplication::translate("calldesk", "更新器不可用"), "gray");
        upd_last_->setText(QCoreApplication::translate("calldesk", "上次检查：—"));
        return;
    }
    const updater::UpdateStats st = ctrl_->updater()->stats(now);
    if (st.last_poll_at_ms > 0) {
        QString t = QCoreApplication::translate("calldesk", "上次检查：%1").arg(fmt_record_time(st.last_poll_at_ms, now));
        if (st.next_poll_at_ms > now) t += QCoreApplication::translate("calldesk", " · 下次 %1").arg(fmt_record_time(st.next_poll_at_ms, now));
        upd_last_->setText(t);
    } else {
        upd_last_->setText(QCoreApplication::translate("calldesk", "上次检查：—"));
    }

    QString text;
    const char* kind = "gray";
    const std::string& state = st.state;
    auto with_reason = [&](QString base) {
        QString r = qs(!st.last_reason.empty() ? st.last_reason : st.last_error);
        if (!r.isEmpty()) base += QStringLiteral("：%1").arg(r);
        return base;
    };
    if (!state.empty()) {
        if (state == "accepted") {
            text = QCoreApplication::translate("calldesk", "已接受更新任务");
            kind = "blue";
        } else if (state == "prepared") {
            text = QCoreApplication::translate("calldesk", "更新包已校验，等待安装");
            kind = "blue";
        } else if (state == "downloading") {
            text = QCoreApplication::translate("calldesk", "正在下载更新…");
            kind = "blue";
        } else if (state == "draining") {
            text = QCoreApplication::translate("calldesk", "等待通话结束（排空）…");
            kind = "amber";
        } else if (state == "installing" || state == "verifying") {
            text = QCoreApplication::translate("calldesk", "正在安装并校验更新…");
            kind = "blue";
        } else if (state == "rolling_back") {
            text = with_reason(QCoreApplication::translate("calldesk", "安装失败，正在回滚"));
            kind = "red";
        } else if (state == "completed") {
            text = QCoreApplication::translate("calldesk", "更新完成，下次启动生效");
            kind = "green";
        } else if (state == "failed") {
            text = with_reason(QCoreApplication::translate("calldesk", "更新失败"));
            kind = "red";
        } else {
            text = qs(state);
            kind = "amber";
        }
    } else if (!st.last_error.empty()) {
        text = QCoreApplication::translate("calldesk", "检查失败：%1").arg(upd_err_text(st.last_error));
        kind = "amber";
    } else if (!st.initialized) {
        text = QCoreApplication::translate("calldesk", "更新器未初始化");
        kind = "gray";
    } else {
        text = QCoreApplication::translate("calldesk", "已是最新版本");
        kind = "green";
    }
    set_chip(upd_state_, text, kind);
}

// ============================================================================
// 基础设置刷新与通用保存
// ============================================================================
void SettingsView::refresh_audio_devices() {
    if (!ctrl_ || !mic_ || !speaker_) return;
    const auto devs = ctrl_->audio_devices();
    QString sig;
    for (const auto& d : devs) {
        sig += qs(d.id) + QLatin1Char('|') + qs(d.name) + QLatin1Char('|') +
               (d.has_input ? QLatin1Char('1') : QLatin1Char('0')) +
               (d.has_output ? QLatin1Char('1') : QLatin1Char('0')) + QLatin1Char(';');
    }
    if (sig == audio_dev_sig_) return;  // 设备列表未变（未热插拔）
    audio_dev_sig_ = sig;
    SettingsStore& s = ctrl_->settings();
    const QString want_in = qs(s.get_string("audio.input", "default"));
    const QString want_out = qs(s.get_string("audio.output", "default"));
    bool changed = false;
    {
        QSignalBlocker b1(mic_);
        QSignalBlocker b2(speaker_);
        mic_->clear();
        speaker_->clear();
        for (const auto& d : devs) {
            if (d.has_input) {
                mic_->addItem(d.is_default ? QCoreApplication::translate("calldesk", "系统默认输入设备") : qs(d.name), qs(d.id));
            }
            if (d.has_output) {
                speaker_->addItem(d.is_default ? QCoreApplication::translate("calldesk", "系统默认输出设备") : qs(d.name), qs(d.id));
            }
        }
        // 已保存设备不在当前列表（热插拔移除/换机）：回退系统默认并同步设置
        int idx = mic_->findData(want_in);
        if (idx < 0) {
            idx = mic_->findData(QStringLiteral("default"));
            if (idx < 0 && mic_->count() > 0) idx = 0;
            const QString now_in = idx >= 0 ? mic_->itemData(idx).toString() : QStringLiteral("default");
            if (now_in != want_in) {
                s.set("audio.input", Json(ss(now_in)));
                changed = true;
            }
        }
        mic_->setCurrentIndex(idx >= 0 ? idx : 0);
        idx = speaker_->findData(want_out);
        if (idx < 0) {
            idx = speaker_->findData(QStringLiteral("default"));
            if (idx < 0 && speaker_->count() > 0) idx = 0;
            const QString now_out = idx >= 0 ? speaker_->itemData(idx).toString() : QStringLiteral("default");
            if (now_out != want_out) {
                s.set("audio.output", Json(ss(now_out)));
                changed = true;
            }
        }
        speaker_->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (changed) ctrl_->apply_audio_settings();
}

void SettingsView::on_audio_test_btn() {
    if (!ctrl_ || !btn_audio_test_ || audio_test_polling_) return;
    if (ctrl_->audio_test_result().state == sip::AudioTestState::Running) return;
    if (!ctrl_->start_audio_test(3000)) {
        const auto r = ctrl_->audio_test_result();
        host_->toast(r.error.empty() ? QCoreApplication::translate("calldesk", "无法启动音频设备自检")
                                     : QCoreApplication::translate("calldesk", "设备自检失败：%1").arg(qs(r.error)),
                     true);
        return;
    }
    audio_test_polling_ = true;
    btn_audio_test_->setEnabled(false);
    btn_audio_test_->setText(QCoreApplication::translate("calldesk", "测试中…"));
    host_->toast(QCoreApplication::translate("calldesk", "已启动音频设备自检：扬声器 → 麦克风（约 3 秒）"));
    auto* timer = new QTimer(this);
    timer->setInterval(120);
    connect(timer, &QTimer::timeout, this, [this, timer]() {
        const auto r = ctrl_->audio_test_result();
        if (r.state == sip::AudioTestState::Running) return;
        timer->stop();
        timer->deleteLater();
        audio_test_polling_ = false;
        if (btn_audio_test_) {
            btn_audio_test_->setEnabled(true);
            btn_audio_test_->setText(QCoreApplication::translate("calldesk", "测试设备"));
        }
        if (r.state == sip::AudioTestState::Done) {
            if (r.input_level_permille >= 0) {
                const int pct = r.input_level_permille / 10;
                if (pct < 3) {
                    host_->toast(QCoreApplication::translate("calldesk", "设备自检完成：未检测到明显麦克风输入（%1%），请检查输入设备或静音键")
                                     .arg(pct),
                                 true);
                } else {
                    host_->toast(QCoreApplication::translate("calldesk", "设备自检完成：输入电平 %1%，已通过扬声器播放测试音").arg(pct));
                }
            } else {
                host_->toast(QCoreApplication::translate("calldesk", "设备自检完成，但未采集到麦克风音频（请检查输入设备）"), true);
            }
        } else {
            host_->toast(QCoreApplication::translate("calldesk", "设备自检失败：%1").arg(r.error.empty() ? QCoreApplication::translate("calldesk", "未知错误")
                                                                              : qs(r.error)),
                         true);
        }
    });
    timer->start();
}

void SettingsView::refresh_basics() {
    SettingsStore& s = ctrl_->settings();
    refresh_audio_devices();
    {
        QSignalBlocker b1(mic_);
        QSignalBlocker b2(speaker_);
        QSignalBlocker b3(ringtone_);
        QSignalBlocker b4(volume_);
        select_data(mic_, qs(s.get_string("audio.input", "default")));
        select_data(speaker_, qs(s.get_string("audio.output", "default")));
        select_data(ringtone_, qs(s.get_string("audio.ringtone", "classic")));
        int vol = s.get_int("audio.volume", 72);
        if (vol < 0) vol = 0;
        if (vol > 100) vol = 100;
        volume_->setValue(vol);
        if (volume_label_) volume_label_->setText(QCoreApplication::translate("calldesk", "当前 %1%").arg(vol));
    }
    aec_->set_checked_silent(s.get_bool("audio.aec", true));
    ai_ns_->set_checked_silent(s.get_bool("audio.ai_ns", true));

    rec_auto_->set_checked_silent(s.get_bool("recording.auto", true));
    {
        QSignalBlocker b1(rec_format_);
        QSignalBlocker b2(rec_retention_);
        select_data(rec_format_, qs(s.get_string("recording.format", "wav16")));
        select_data(rec_retention_, s.get_int("recording.retention_days", 180));
    }
    const std::string dir_setting = s.get_string("recording.dir", "~/CallDesk/recordings");
    rec_dir_->setText(qs(paths::expand_home(dir_setting)));
    rec_dir_->setToolTip(qs(paths::expand_home(dir_setting)));
    rec_clean_->set_checked_silent(s.get_bool("recording.auto_clean", true));
    rec_mask_->set_checked_silent(s.get_bool("recording.mask_sensitive", true));

    notify_popup_->set_checked_silent(s.get_bool("notify.incoming_popup", true));
    notify_transcript_->set_checked_silent(s.get_bool("notify.transcript_done", true));
    notify_missed_->set_checked_silent(s.get_bool("notify.missed_reminder", true));

    gen_launch_->set_checked_silent(s.get_bool("general.launch_at_login", true));
    gen_tray_->set_checked_silent(s.get_bool("general.minimize_to_tray", true));
    {
        QSignalBlocker b1(gen_hotkey_);
        QSignalBlocker b2(gen_lang_);
        QSignalBlocker b3(gen_appearance_);
        select_data(gen_hotkey_, qs(s.get_string("general.answer_hotkey", "F8")));
        select_data(gen_lang_, qs(s.get_string("general.language", "zh-CN")));
        select_data(gen_appearance_, qs(s.get_string("general.appearance", "system")));
    }
}

void SettingsView::refresh() {
    refresh_basics();
    refresh_mail();
    refresh_tele();
    refresh_diag();
    refresh_upd();
}

void SettingsView::save_setting(const std::string& key, const Json& value, const std::string& section) {
    std::string err;
    if (!ctrl_->settings().set(key, value, &err)) {
        host_->toast(QCoreApplication::translate("calldesk", "保存设置失败：%1").arg(qs(err)), true);
        return;
    }
    ctrl_->on_settings_changed(section);
}

}  // namespace calldesk::ui
