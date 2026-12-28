// SPDX-License-Identifier: GPL-3.0-or-later
// 账号与线路：左侧线路列表 + 右侧配置表单（基础信息 / 连接与安全 / DNS SRV 与出站代理 / 编码与路由 / 自动应答与 AI）
#include <QAbstractButton>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <functional>

#include "app/app_controller.h"
#include "core/format.h"
#include "sip/account_rules.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

namespace {

QString type_label(const std::string& t) {
    if (t == "trunk") return QCoreApplication::translate("calldesk", "运营商 SIP Trunk");
    if (t == "intercom") return QCoreApplication::translate("calldesk", "内线中继");
    return QCoreApplication::translate("calldesk", "PBX 分机");
}

const char* type_chip_kind(const std::string& t) {
    if (t == "trunk") return "teal";
    if (t == "intercom") return "gray";
    return "blue";
}

QString type_icon(const std::string& t) {
    if (t == "trunk") return QStringLiteral("◎");
    if (t == "intercom") return QStringLiteral("▤");
    return QStringLiteral("◈");
}

QString short_type_label(const std::string& t) {
    if (t == "trunk") return QCoreApplication::translate("calldesk", "运营商");
    if (t == "intercom") return QCoreApplication::translate("calldesk", "内线");
    return QStringLiteral("PBX");
}

QString codec_label(const std::string& c) {
    if (c == "PCMA") return QStringLiteral("G.711A / PCMA");
    if (c == "opus") return QStringLiteral("Opus");
    if (c == "G722") return QStringLiteral("G.722");
    if (c == "PCMU") return QStringLiteral("G.711U / PCMU");
    return qs(c);
}

QColor reg_dot_color(sip::RegState s, bool enabled) {
    if (!enabled || s == sip::RegState::Disabled) return QColor("#B8C4D6");
    switch (s) {
        case sip::RegState::Registered: return QColor("#12A150");
        case sip::RegState::Registering: return QColor("#C77700");
        case sip::RegState::Failed:
        case sip::RegState::Expired: return QColor("#E03131");
        default: return QColor("#B8C4D6");
    }
}

QWidget* form_field(const QString& title, QWidget* input, const QString& hint = QString(),
                    QWidget* parent = nullptr) {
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

QWidget* sec_title(const QString& text, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    h->addWidget(label(text, 11, 600, "#7C8CA2", w));
    auto* ln = new QFrame(w);
    ln->setFixedHeight(1);
    ln->setStyleSheet(QStringLiteral("background:#EDF1F7; border:none;"));
    h->addWidget(ln, 1);
    return w;
}

QFrame* switch_box(const QString& title, const QString& desc, Switch* sw, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("soft", true);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(12, 8, 12, 8);
    h->setSpacing(12);
    auto* v = new QVBoxLayout();
    v->setSpacing(2);
    v->addWidget(label(title, 12, 500, "#16233A", f));
    auto* d = label(desc, 11, 400, "#8B99AD", f);
    d->setWordWrap(true);
    v->addWidget(d);
    h->addLayout(v, 1);
    h->addWidget(sw, 0, Qt::AlignVCenter);
    return f;
}

void select_data(QComboBox* cb, const QVariant& data) {
    const int idx = cb->findData(data);
    if (idx >= 0) cb->setCurrentIndex(idx);
}

}  // namespace

AccountsView::AccountsView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 20);
    root->setSpacing(16);

    // ---------------- 左：线路列表 ----------------
    auto* left_col = new QVBoxLayout();
    left_col->setSpacing(12);
    auto* list_card = card(this);
    list_card->setFixedWidth(282);
    auto* lv = new QVBoxLayout(list_card);
    lv->setContentsMargins(12, 12, 12, 12);
    lv->setSpacing(6);

    auto* head = new QHBoxLayout();
    head->setSpacing(6);
    head->addWidget(label(QCoreApplication::translate("calldesk", "线路与账号"), 13, 600, "#16233A", list_card));
    count_label_ = label(QCoreApplication::translate("calldesk", "0 条"), 11, 400, "#8B99AD", list_card);
    head->addWidget(count_label_);
    head->addStretch(1);
    lv->addLayout(head);

    auto* scroll = new QScrollArea(list_card);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_box_ = new QWidget(scroll);
    auto* lb = new QVBoxLayout(list_box_);
    lb->setContentsMargins(0, 0, 6, 0);
    lb->setSpacing(4);
    scroll->setWidget(list_box_);
    lv->addWidget(scroll, 1);

    auto* add_btn = new QPushButton(QCoreApplication::translate("calldesk", "＋ 新增线路"), list_card);
    add_btn->setObjectName("accAdd");
    add_btn->setCursor(Qt::PointingHandCursor);
    add_btn->setFocusPolicy(Qt::NoFocus);
    auto* menu = new QMenu(add_btn);
    menu->addAction(QCoreApplication::translate("calldesk", "PBX 分机"), this, [this]() { start_new(QStringLiteral("pbx")); });
    menu->addAction(QCoreApplication::translate("calldesk", "运营商 SIP Trunk"), this,
                    [this]() { start_new(QStringLiteral("trunk")); });
    menu->addAction(QCoreApplication::translate("calldesk", "内线中继"), this,
                    [this]() { start_new(QStringLiteral("intercom")); });
    add_btn->setMenu(menu);
    lv->addWidget(add_btn);

    left_col->addWidget(list_card, 1);

    // 说明条
    auto* note = new QFrame(this);
    note->setObjectName("accNote");
    auto* nh = new QHBoxLayout(note);
    nh->setContentsMargins(11, 10, 11, 10);
    auto* note_lbl = new QLabel(note);
    note_lbl->setTextFormat(Qt::RichText);
    note_lbl->setWordWrap(true);
    note_lbl->setText(QCoreApplication::translate("calldesk",
        "<span style='color:#3F5168; font-weight:600;'>PBX 与运营商可同时配置：</span>"
        "<span style='color:#6D7E95;'>呼入按注册线路自动路由，外呼可在拨号台切换线路或设置默认外呼线路；"
        "支持 DNS SRV 自动发现与 Outbound Proxy。</span>"));
    nh->addWidget(note_lbl);
    left_col->addWidget(note);
    root->addLayout(left_col);

    // ---------------- 右：配置表单 ----------------
    auto* form_card = card(this);
    root->addWidget(form_card, 1);
    auto* fv = new QVBoxLayout(form_card);
    fv->setContentsMargins(0, 0, 0, 0);
    fv->setSpacing(0);

    // 头部
    auto* fhead = new QWidget(form_card);
    auto* fh = new QHBoxLayout(fhead);
    fh->setContentsMargins(18, 15, 18, 12);
    fh->setSpacing(10);
    auto* head_icon = new QLabel(fhead);
    head_icon->setObjectName("accIconBig");
    head_icon->setFixedSize(38, 38);
    head_icon->setAlignment(Qt::AlignCenter);
    head_icon->setText(QStringLiteral("◈"));
    fh->addWidget(head_icon);
    auto* title_col = new QVBoxLayout();
    title_col->setSpacing(3);
    f_title_ = label(QString(), 15, 600, "#16233A", fhead);
    title_col->addWidget(f_title_);
    auto* meta_row = new QHBoxLayout();
    meta_row->setSpacing(6);
    f_type_chip_ = chip(QCoreApplication::translate("calldesk", "PBX 分机"), "blue", fhead);
    f_status_ = chip(QCoreApplication::translate("calldesk", "未启用"), "gray", fhead);
    f_sub_ = label(QString(), 11, 400, "#8B99AD", fhead);
    f_sub_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    f_sub_->setMinimumWidth(0);
    meta_row->addWidget(f_type_chip_);
    meta_row->addWidget(f_status_);
    meta_row->addWidget(f_sub_, 1);
    title_col->addLayout(meta_row);
    fh->addLayout(title_col, 1);
    fh->addWidget(label(QCoreApplication::translate("calldesk", "启用"), 12, 400, "#4E6079", fhead));
    f_enabled_ = new Switch(fhead);
    f_enabled_->setToolTip(QCoreApplication::translate("calldesk", "启用该线路"));
    fh->addWidget(f_enabled_);
    btn_test_ = btn(QCoreApplication::translate("calldesk", "测试连接"), "ghost", fhead);
    btn_test_->setFixedHeight(32);
    btn_test_->setFocusPolicy(Qt::NoFocus);
    fh->addWidget(btn_test_);
    fv->addWidget(fhead);
    fv->addWidget(hline(form_card));

    // 表单体（滚动）
    auto* scroll_body = new QScrollArea(form_card);
    scroll_body->setWidgetResizable(true);
    scroll_body->setFrameShape(QFrame::NoFrame);
    scroll_body->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget(scroll_body);
    auto* bv = new QVBoxLayout(body);
    bv->setContentsMargins(18, 14, 18, 10);
    bv->setSpacing(14);

    // ---- 基础信息 ----
    f_name_ = new QLineEdit(body);
    f_name_->setPlaceholderText(QCoreApplication::translate("calldesk", "如：上海 PBX 分机 8001"));
    f_name_->setMaxLength(40);
    f_type_ = new QComboBox(body);
    f_type_->addItem(QCoreApplication::translate("calldesk", "PBX 分机"), QStringLiteral("pbx"));
    f_type_->addItem(QCoreApplication::translate("calldesk", "运营商 SIP Trunk"), QStringLiteral("trunk"));
    f_type_->addItem(QCoreApplication::translate("calldesk", "内线中继"), QStringLiteral("intercom"));
    f_display_ = new QComboBox(body);
    f_display_->setEditable(true);
    f_display_->lineEdit()->setPlaceholderText(QCoreApplication::translate("calldesk", "坐席显示名，如：客服一组"));
    f_user_ = new QComboBox(body);
    f_user_->setEditable(true);
    f_user_->lineEdit()->setPlaceholderText(QCoreApplication::translate("calldesk", "分机号或 SIP 用户名"));
    f_pass_ = new QLineEdit(body);
    f_pass_->setEchoMode(QLineEdit::Password);
    f_pass_->setMaxLength(128);
    f_domain_ = new QComboBox(body);
    f_domain_->setEditable(true);
    f_domain_->lineEdit()->setPlaceholderText(QCoreApplication::translate("calldesk", "如：pbx.yunqi.example.com"));

    bv->addWidget(sec_title(QCoreApplication::translate("calldesk", "基础信息"), body));
    auto* g1 = new QGridLayout();
    g1->setHorizontalSpacing(14);
    g1->setVerticalSpacing(12);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "线路名称"), f_name_, QString(), body), 0, 0);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "线路类型"), f_type_, QString(), body), 0, 1);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "显示名称（Caller ID）"), f_display_, QString(), body), 1, 0);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "用户名 / 分机号"), f_user_, QString(), body), 1, 1);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "认证密码"), f_pass_, QString(), body), 2, 0);
    g1->addWidget(form_field(QCoreApplication::translate("calldesk", "域名 / Realm"), f_domain_, QString(), body), 2, 1);
    g1->setColumnStretch(0, 1);
    g1->setColumnStretch(1, 1);
    bv->addLayout(g1);

    // ---- 连接与安全 ----
    f_server_ = new QLineEdit(body);
    f_server_->setProperty("mono", "true");
    f_server_->setPlaceholderText(QStringLiteral("sip:pbx.example.com:5060"));
    f_transport_ = new QComboBox(body);
    f_transport_->addItem(QStringLiteral("UDP"), QStringLiteral("udp"));
    f_transport_->addItem(QStringLiteral("TCP"), QStringLiteral("tcp"));
    f_transport_->addItem(QStringLiteral("TLS"), QStringLiteral("tls"));
    f_srtp_ = new QComboBox(body);
    f_srtp_->addItem(QCoreApplication::translate("calldesk", "可选（优先加密）"), QStringLiteral("optional"));
    f_srtp_->addItem(QCoreApplication::translate("calldesk", "关闭"), QStringLiteral("off"));
    f_srtp_->addItem(QCoreApplication::translate("calldesk", "强制"), QStringLiteral("mandatory"));
    f_reg_ = new QSpinBox(body);
    f_reg_->setRange(60, 3600);
    f_reg_->setSingleStep(30);
    f_reg_->setSuffix(QCoreApplication::translate("calldesk", " 秒"));
    f_keep_ = new QSpinBox(body);
    f_keep_->setRange(10, 300);
    f_keep_->setSingleStep(5);
    f_keep_->setSuffix(QCoreApplication::translate("calldesk", " 秒"));
    f_stun_ = new QLineEdit(body);
    f_stun_->setProperty("mono", "true");
    f_stun_->setPlaceholderText(QCoreApplication::translate("calldesk", "stun:stun.example.com:3478（可选）"));

    bv->addWidget(sec_title(QCoreApplication::translate("calldesk", "连接与安全"), body));
    auto* g2 = new QGridLayout();
    g2->setHorizontalSpacing(14);
    g2->setVerticalSpacing(12);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "SIP 服务器 / Proxy"), f_server_,
                             QCoreApplication::translate("calldesk", "格式：sip:主机:端口 或 sips:主机:端口；未写端口时 UDP/TCP 用 5060，TLS 用 5061"),
                             body),
                  0, 0, 1, 2);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "传输方式"), f_transport_, QString(), body), 1, 0);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "媒体加密（SRTP）"), f_srtp_, QString(), body), 1, 1);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "注册有效期（秒）"), f_reg_, QString(), body), 2, 0);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "心跳间隔（秒）"), f_keep_, QString(), body), 2, 1);
    g2->addWidget(form_field(QCoreApplication::translate("calldesk", "STUN / TURN 服务器"), f_stun_,
                             QCoreApplication::translate("calldesk", "可选；格式：stun:主机:端口 或 turn:主机:端口"), body),
                  3, 0, 1, 2);
    g2->setColumnStretch(0, 1);
    g2->setColumnStretch(1, 1);
    bv->addLayout(g2);

    // ---- DNS SRV 与出站代理 ----
    f_srv_on_ = new Switch(body);
    f_srv_domain_ = new QLineEdit(body);
    f_srv_domain_->setProperty("mono", "true");
    f_srv_domain_->setPlaceholderText(QCoreApplication::translate("calldesk", "如：_sips._tcp.example.com（可留空）"));
    f_srv_mode_ = new QComboBox(body);
    f_srv_mode_->addItem(QCoreApplication::translate("calldesk", "优先 SRV，回退 A 记录"), QStringLiteral("srv_prefer"));
    f_srv_mode_->addItem(QCoreApplication::translate("calldesk", "仅 SRV（不回退）"), QStringLiteral("srv_only"));
    f_srv_mode_->addItem(QCoreApplication::translate("calldesk", "关闭（直连 SIP 服务器）"), QStringLiteral("off"));
    f_ob_on_ = new Switch(body);
    f_outbound_ = new QLineEdit(body);
    f_outbound_->setProperty("mono", "true");
    f_outbound_->setPlaceholderText(QStringLiteral("sip:proxy.example.com:5080;transport=tcp"));
    f_ob_auth_ = new QComboBox(body);
    f_ob_auth_->addItem(QCoreApplication::translate("calldesk", "与账号凭证相同"), QStringLiteral("same"));
    f_ob_auth_->addItem(QCoreApplication::translate("calldesk", "使用单独代理账号"), QStringLiteral("separate"));
    f_ob_auth_->addItem(QCoreApplication::translate("calldesk", "无需认证"), QStringLiteral("none"));
    f_ob_media_ = new QComboBox(body);
    f_ob_media_->addItem(QCoreApplication::translate("calldesk", "仅 SIP 信令走代理（推荐）"), QStringLiteral("sip_only"));
    f_ob_media_->addItem(QCoreApplication::translate("calldesk", "信令与 RTP 媒体均经代理"), QStringLiteral("sip_rtp"));
    f_ob_user_ = new QLineEdit(body);
    f_ob_user_->setPlaceholderText(QCoreApplication::translate("calldesk", "代理账号用户名"));

    bv->addWidget(sec_title(QCoreApplication::translate("calldesk", "DNS SRV 与出站代理"), body));
    bv->addWidget(switch_box(QCoreApplication::translate("calldesk", "DNS SRV 自动发现"),
                             QCoreApplication::translate("calldesk", "按 RFC 3263 查询 _sip._udp / _sip._tcp / _sips._tcp，自动获取主机、端口、优先级与权重"),
                             f_srv_on_, body));
    auto* g3 = new QGridLayout();
    g3->setHorizontalSpacing(14);
    g3->setVerticalSpacing(12);
    g3->addWidget(form_field(QCoreApplication::translate("calldesk", "SRV 查询域名"), f_srv_domain_,
                             QCoreApplication::translate("calldesk", "留空则按「域名 / Realm」自动拼接；也支持填写 yunqi.example.com 自动推导"),
                             body),
                  0, 0);
    g3->addWidget(form_field(QCoreApplication::translate("calldesk", "解析策略"), f_srv_mode_, QString(), body), 0, 1);
    g3->setColumnStretch(0, 1);
    g3->setColumnStretch(1, 1);
    bv->addLayout(g3);
    bv->addWidget(switch_box(QCoreApplication::translate("calldesk", "启用出站代理（Outbound Proxy）"),
                             QCoreApplication::translate("calldesk", "所有 SIP 请求经指定代理转发，适用于 NAT、专网与运营商接入；可与 DNS SRV 同时使用"),
                             f_ob_on_, body));
    auto* g4 = new QGridLayout();
    g4->setHorizontalSpacing(14);
    g4->setVerticalSpacing(12);
    g4->addWidget(form_field(QCoreApplication::translate("calldesk", "Outbound Proxy 地址"), f_outbound_,
                             QCoreApplication::translate("calldesk", "格式：sip:主机:端口;transport=tcp|tls|udp；也可只写 sip:主机 由 SRV 解析代理端口"),
                             body),
                  0, 0, 1, 2);
    g4->addWidget(form_field(QCoreApplication::translate("calldesk", "代理认证"), f_ob_auth_, QString(), body), 1, 0);
    g4->addWidget(form_field(QCoreApplication::translate("calldesk", "媒体（RTP）路径"), f_ob_media_, QString(), body), 1, 1);
    f_ob_user_wrap_ = form_field(QCoreApplication::translate("calldesk", "代理账号（单独认证）"), f_ob_user_,
                                 QCoreApplication::translate("calldesk", "仅在「使用单独代理账号」时需要填写"), body);
    g4->addWidget(f_ob_user_wrap_, 2, 0, 1, 2);
    g4->setColumnStretch(0, 1);
    g4->setColumnStretch(1, 1);
    bv->addLayout(g4);

    // ---- 编码与路由 ----
    bv->addWidget(sec_title(QCoreApplication::translate("calldesk", "编码与路由"), body));
    auto* codec_wrap = new QWidget(body);
    auto* cv = new QVBoxLayout(codec_wrap);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(6);
    cv->addWidget(label(QCoreApplication::translate("calldesk", "编码优先级（按顺序协商）"), 11, 500, "#5C6D85", codec_wrap));
    auto* codec_row = new QHBoxLayout();
    codec_row->setSpacing(6);
    codec_box_ = new QWidget(codec_wrap);
    auto* cbl = new QHBoxLayout(codec_box_);
    cbl->setContentsMargins(0, 0, 0, 0);
    cbl->setSpacing(6);
    codec_row->addWidget(codec_box_);
    codec_up_ = icon_btn(QStringLiteral("↑"), QCoreApplication::translate("calldesk", "上移所选编码"), codec_wrap);
    codec_down_ = icon_btn(QStringLiteral("↓"), QCoreApplication::translate("calldesk", "下移所选编码"), codec_wrap);
    codec_up_->setFixedSize(30, 30);
    codec_down_->setFixedSize(30, 30);
    codec_up_->setFocusPolicy(Qt::NoFocus);
    codec_down_->setFocusPolicy(Qt::NoFocus);
    codec_row->addWidget(codec_up_);
    codec_row->addWidget(codec_down_);
    codec_row->addStretch(1);
    cv->addLayout(codec_row);
    auto* codec_hint = label(QCoreApplication::translate("calldesk", "点击选择一个编码，再用 ↑ ↓ 调整协商顺序；排在前面的编码优先使用"), 11, 400, "#8B99AD", codec_wrap);
    cv->addWidget(codec_hint);
    bv->addWidget(codec_wrap);

    f_prefix_ = new QComboBox(body);
    f_prefix_->setEditable(true);
    f_prefix_->lineEdit()->setPlaceholderText(QCoreApplication::translate("calldesk", "如 9（可留空）"));
    f_prefix_->lineEdit()->setMaxLength(6);
    f_conc_ = new QComboBox(body);
    f_conc_->addItem(QCoreApplication::translate("calldesk", "1 路（当前坐席）"), 1);
    f_conc_->addItem(QCoreApplication::translate("calldesk", "2 路"), 2);
    f_conc_->addItem(QCoreApplication::translate("calldesk", "4 路"), 4);
    auto* g5 = new QGridLayout();
    g5->setHorizontalSpacing(14);
    g5->setVerticalSpacing(12);
    g5->addWidget(form_field(QCoreApplication::translate("calldesk", "外呼前缀"), f_prefix_,
                             QCoreApplication::translate("calldesk", "外呼时自动加在号码前；3–6 位分机号不加前缀"), body),
                  0, 0);
    g5->addWidget(form_field(QCoreApplication::translate("calldesk", "最大并发通话"), f_conc_, QString(), body), 0, 1);
    g5->setColumnStretch(0, 1);
    g5->setColumnStretch(1, 1);
    bv->addLayout(g5);

    // ---- 自动应答与 AI ----
    bv->addWidget(sec_title(QCoreApplication::translate("calldesk", "自动应答与 AI"), body));
    f_auto_answer_ = new Switch(body);
    f_ai_auto_ = new Switch(body);
    f_ai_auto_->set_ai(true);
    auto* g6 = new QGridLayout();
    g6->setHorizontalSpacing(14);
    g6->setVerticalSpacing(10);
    g6->addWidget(switch_box(QCoreApplication::translate("calldesk", "来电自动接听"),
                             QCoreApplication::translate("calldesk", "此线路呼入时由坐席端立即接听"), f_auto_answer_, body),
                  0, 0);
    g6->addWidget(switch_box(QCoreApplication::translate("calldesk", "AI 自动接待"),
                             QCoreApplication::translate("calldesk", "来电接通后直接交给 AI 接管对话"), f_ai_auto_, body),
                  0, 1);
    g6->setColumnStretch(0, 1);
    g6->setColumnStretch(1, 1);
    bv->addLayout(g6);
    bv->addStretch(1);

    scroll_body->setWidget(body);
    fv->addWidget(scroll_body, 1);

    // 底部操作条
    auto* foot = new QFrame(form_card);
    foot->setObjectName("formFoot");
    auto* ft = new QHBoxLayout(foot);
    ft->setContentsMargins(18, 11, 18, 11);
    ft->setSpacing(8);
    btn_delete_ = btn(QCoreApplication::translate("calldesk", "删除线路"), "dangerGhost", foot);
    btn_delete_->setFixedHeight(32);
    btn_delete_->setFocusPolicy(Qt::NoFocus);
    ft->addWidget(btn_delete_);
    btn_default_ = btn(QCoreApplication::translate("calldesk", "设为默认外呼线路"), "ghost", foot);
    btn_default_->setFixedHeight(32);
    btn_default_->setFocusPolicy(Qt::NoFocus);
    ft->addWidget(btn_default_);
    ft->addStretch(1);
    auto* cancel_btn = btn(QCoreApplication::translate("calldesk", "取消"), "ghost", foot);
    cancel_btn->setFocusPolicy(Qt::NoFocus);
    ft->addWidget(cancel_btn);
    auto* save_btn = btn(QCoreApplication::translate("calldesk", "保存更改"), "primary", foot);
    save_btn->setFocusPolicy(Qt::NoFocus);
    ft->addWidget(save_btn);
    fv->addWidget(foot);

    // ---------------- 信号 ----------------
    connect(f_name_, &QLineEdit::textEdited, this, [this](const QString& t) {
        if (loading_form_) return;
        edit_.name = ss(t.trimmed());
        const QString shown = t.trimmed();
        f_title_->setText(shown.isEmpty() ? (is_new() ? QCoreApplication::translate("calldesk", "新建线路") : QCoreApplication::translate("calldesk", "未命名线路"))
                                          : shown);
    });
    connect(f_type_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_form_) return;
        edit_.type = ss(f_type_->currentData().toString());
        set_chip(f_type_chip_, type_label(edit_.type), type_chip_kind(edit_.type));
    });
    connect(f_display_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        if (!loading_form_) edit_.display = ss(t.trimmed());
    });
    connect(f_user_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        if (!loading_form_) edit_.username = ss(t.trimmed());
    });
    connect(f_domain_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        if (!loading_form_) edit_.domain = ss(t.trimmed());
    });
    connect(f_transport_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!loading_form_) edit_.transport = sip::transport_from_string(ss(f_transport_->currentData().toString()));
    });
    connect(f_srtp_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!loading_form_) edit_.srtp = sip::srtp_from_string(ss(f_srtp_->currentData().toString()));
    });
    connect(f_reg_, &QSpinBox::valueChanged, this, [this](int v) {
        if (!loading_form_) edit_.reg_expires = v;
    });
    connect(f_keep_, &QSpinBox::valueChanged, this, [this](int v) {
        if (!loading_form_) edit_.keepalive = v;
    });
    connect(f_stun_, &QLineEdit::textEdited, this, [this](const QString& t) {
        if (!loading_form_) edit_.stun = ss(t.trimmed());
    });
    connect(f_srv_on_, &QAbstractButton::toggled, this, [this](bool on) {
        if (!loading_form_) edit_.srv_on = on;
    });
    connect(f_srv_domain_, &QLineEdit::textEdited, this, [this](const QString& t) {
        if (!loading_form_) edit_.srv_domain = ss(t.trimmed());
    });
    connect(f_srv_mode_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!loading_form_) edit_.srv_mode = sip::srv_mode_from_string(ss(f_srv_mode_->currentData().toString()));
    });
    connect(f_ob_on_, &QAbstractButton::toggled, this, [this](bool on) {
        if (!loading_form_) edit_.ob_on = on;
    });
    connect(f_outbound_, &QLineEdit::textEdited, this, [this](const QString& t) {
        if (!loading_form_) edit_.ob_proxy = ss(t.trimmed());
    });
    connect(f_ob_auth_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_form_) return;
        edit_.ob_auth = sip::proxy_auth_from_string(ss(f_ob_auth_->currentData().toString()));
        if (f_ob_user_wrap_) f_ob_user_wrap_->setVisible(edit_.ob_auth == sip::ProxyAuth::Separate);
    });
    connect(f_ob_media_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!loading_form_) edit_.ob_media = sip::proxy_media_from_string(ss(f_ob_media_->currentData().toString()));
    });
    connect(f_ob_user_, &QLineEdit::textEdited, this, [this](const QString& t) {
        if (!loading_form_) edit_.ob_username = ss(t.trimmed());
    });
    connect(f_prefix_, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        if (!loading_form_) edit_.prefix = ss(t.trimmed());
    });
    connect(f_conc_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!loading_form_) edit_.max_concurrency = f_conc_->currentData().toInt();
    });
    connect(f_auto_answer_, &QAbstractButton::toggled, this, [this](bool on) {
        if (!loading_form_) edit_.auto_answer = on;
    });
    connect(f_ai_auto_, &QAbstractButton::toggled, this, [this](bool on) {
        if (!loading_form_) edit_.ai_auto_receive = on;
    });
    connect(codec_up_, &QPushButton::clicked, this, [this]() {
        if (codec_index_ <= 0 || codec_index_ >= static_cast<int>(edit_.codecs.size())) return;
        std::swap(edit_.codecs[codec_index_], edit_.codecs[codec_index_ - 1]);
        --codec_index_;
        rebuild_codecs();
    });
    connect(codec_down_, &QPushButton::clicked, this, [this]() {
        if (codec_index_ < 0 || codec_index_ + 1 >= static_cast<int>(edit_.codecs.size())) return;
        std::swap(edit_.codecs[codec_index_], edit_.codecs[codec_index_ + 1]);
        ++codec_index_;
        rebuild_codecs();
    });

    connect(f_enabled_, &QAbstractButton::toggled, this, [this](bool on) {
        if (loading_form_ || is_new() || editing_id_.empty()) return;
        std::string err;
        if (!ctrl_->set_account_enabled(editing_id_, on, &err)) {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "操作失败").toStdString() : err), true);
            loading_form_ = true;
            f_enabled_->set_checked_silent(!on);
            loading_form_ = false;
            return;
        }
        edit_.enabled = on;
        host_->toast(on ? QCoreApplication::translate("calldesk", "线路已启用，正在注册 SIP 账号…")
                        : QCoreApplication::translate("calldesk", "线路已停用，已取消注册"));
        host_->refresh_all();
    });

    connect(btn_test_, &QPushButton::clicked, this, [this]() {
        if (editing_id_.empty()) return;
        const sip::TestResult r = ctrl_->sip().test_connection(editing_id_);
        QString msg = qs(r.message);
        if (msg.isEmpty()) msg = r.ok ? QCoreApplication::translate("calldesk", "连接测试通过") : QCoreApplication::translate("calldesk", "连接测试失败");
        host_->toast(msg, !r.ok);
    });

    connect(btn_default_, &QPushButton::clicked, this, [this]() {
        if (editing_id_.empty()) return;
        std::string err;
        if (!ctrl_->set_default_account(editing_id_, &err)) {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "设置默认外呼线路失败").toStdString() : err), true);
            return;
        }
        host_->toast(QCoreApplication::translate("calldesk", "已将「%1」设为默认外呼线路").arg(qs(edit_.name)));
        host_->refresh_all();
    });

    connect(btn_delete_, &QPushButton::clicked, this, [this]() {
        if (editing_id_.empty()) return;
        const auto answer = QMessageBox::question(
            this, QCoreApplication::translate("calldesk", "删除线路"),
            QCoreApplication::translate("calldesk", "确定删除线路「%1」吗？删除后将停止注册，且不可恢复。").arg(qs(edit_.name)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
        std::string err;
        if (!ctrl_->remove_account(editing_id_, &err)) {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "删除失败").toStdString() : err), true);
            return;
        }
        host_->toast(QCoreApplication::translate("calldesk", "线路已删除"));
        editing_id_.clear();
        selected_id_.clear();
        new_mode_ = false;
        edit_ = sip::Account{};
        host_->refresh_all();
    });

    connect(cancel_btn, &QPushButton::clicked, this, [this]() {
        // 放弃未保存修改：重新载入当前线路，并回到拨号工作台
        if (!is_new() && !editing_id_.empty()) {
            sip::Account acc;
            if (ctrl_->accounts().get(editing_id_, acc)) {
                edit_ = acc;
                fill_form();
                reload_list();
            }
        }
        host_->navigate(QStringLiteral("dialer"));
    });

    connect(save_btn, &QPushButton::clicked, this, [this]() {
        collect();
        const rules::Validation v = sip::validate_account(edit_);
        if (!v.ok) {
            host_->toast(qs(v.message), true);
            return;
        }
        const std::string pwd = ss(f_pass_->text());
        std::string err;
        if (!ctrl_->save_account(edit_, pwd, &err)) {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "保存线路失败").toStdString() : err), true);
            return;
        }
        editing_id_ = edit_.id;
        selected_id_ = edit_.id;
        new_mode_ = false;
        host_->toast(QCoreApplication::translate("calldesk", "线路配置已保存，正在重新注册 SIP 账号…"));
        fill_form();
        reload_list();
        host_->refresh_all();
    });

    // 初始为空态：首次 refresh() 会载入第一条线路或进入新建
    f_title_->setText(QCoreApplication::translate("calldesk", "线路与账号"));
}

void AccountsView::refresh() {
    rows_ = ctrl_->accounts().list_all();
    if (editing_id_.empty() && !new_mode_) {
        if (!rows_.empty()) {
            load_account(rows_.front().id);
        } else {
            start_new(QStringLiteral("pbx"));
        }
        return;
    }
    reload_list();
    update_header_status();
}

void AccountsView::reload_list() {
    auto* lb = qobject_cast<QVBoxLayout*>(list_box_->layout());
    if (!lb) return;
    while (QLayoutItem* it = lb->takeAt(0)) {
        if (QWidget* w = it->widget()) w->deleteLater();
        delete it;
    }
    count_label_->setText(QCoreApplication::translate("calldesk", "%1 条").arg(rows_.size()));
    if (rows_.empty()) {
        auto* empty = label(QCoreApplication::translate("calldesk", "还没有配置线路\n点击下方「新增线路」开始配置"), 11, 400, "#8B99AD", list_box_);
        empty->setAlignment(Qt::AlignCenter);
        empty->setWordWrap(true);
        empty->setMinimumHeight(120);
        lb->addWidget(empty);
        lb->addStretch(1);
        empty->show();
        lb->activate();
        return;
    }
    for (const auto& acc : rows_) {
        const QString id = qs(acc.id);
        auto* b = new QPushButton(list_box_);
        b->setObjectName("accItem");
        b->setProperty("active", id == qs(selected_id_) && !is_new());
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(58);
        auto* h = new QHBoxLayout(b);
        h->setContentsMargins(10, 8, 10, 8);
        h->setSpacing(10);

        auto* ic = new QLabel(type_icon(acc.type), b);
        ic->setObjectName("accIcon");
        ic->setFixedSize(34, 34);
        ic->setAlignment(Qt::AlignCenter);
        h->addWidget(ic);

        auto* v = new QVBoxLayout();
        v->setSpacing(3);
        auto* top = new QHBoxLayout();
        top->setSpacing(6);
        auto* name = label(qs(acc.name), 12, 600, "#16233A", b);
        top->addWidget(name);
        top->addWidget(chip(short_type_label(acc.type), type_chip_kind(acc.type), b));
        top->addStretch(1);
        v->addLayout(top);

        QString sub;
        if (acc.type == "pbx") {
            sub = QCoreApplication::translate("calldesk", "分机 %1").arg(qs(acc.username));
        } else {
            sub = qs(format_dial_display(acc.username));
            if (sub.isEmpty()) sub = qs(acc.username);
        }
        if (acc.is_default_outbound) {
            sub += QCoreApplication::translate("calldesk", " · 默认外呼");
        } else if (!acc.enabled) {
            sub += QCoreApplication::translate("calldesk", " · 未启用");
        }
        v->addWidget(label(sub, 11, 400, "#8B99AD", b));
        h->addLayout(v, 1);

        const sip::RegRuntime rt = ctrl_->sip().registration(acc.id);
        auto* dot = new QLabel(b);
        dot->setFixedSize(8, 8);
        dot->setStyleSheet(QStringLiteral("background:%1; border-radius:4px;")
                               .arg(reg_dot_color(rt.state, acc.enabled).name()));
        dot->setToolTip(QCoreApplication::translate("calldesk", "注册状态：%1").arg(qs(sip::to_string(rt.state))));
        h->addWidget(dot, 0, Qt::AlignVCenter);

        connect(b, &QPushButton::clicked, this, [this, acc]() {
            if (!is_new() && editing_id_ == acc.id) return;
            load_account(acc.id);
        });
        lb->addWidget(b);
        b->show();
    }
    lb->addStretch(1);
    lb->activate();
    list_box_->show();
}

void AccountsView::load_account(const std::string& id) {
    sip::Account acc;
    if (!ctrl_->accounts().get(id, acc)) {
        host_->toast(QCoreApplication::translate("calldesk", "线路不存在或已被删除"), true);
        rows_ = ctrl_->accounts().list_all();
        editing_id_.clear();
        selected_id_.clear();
        new_mode_ = false;
        refresh();
        return;
    }
    edit_ = acc;
    editing_id_ = id;
    selected_id_ = id;
    new_mode_ = false;
    fill_form();
    reload_list();
}

void AccountsView::start_new(const QString& type) {
    new_mode_ = true;
    editing_id_.clear();
    selected_id_.clear();
    edit_ = sip::Account{};
    edit_.type = ss(type);
    edit_.enabled = true;
    edit_.transport = sip::Transport::Udp;
    edit_.srtp = sip::SrtpMode::Optional;
    edit_.reg_expires = 300;
    edit_.keepalive = 30;
    edit_.srv_mode = sip::SipMode::PreferSrv;
    edit_.ob_auth = sip::ProxyAuth::Same;
    edit_.ob_media = sip::ProxyMedia::SipOnly;
    edit_.codecs = {"PCMA", "opus", "G722", "PCMU"};
    edit_.max_concurrency = 1;
    edit_.auto_answer = false;
    edit_.ai_auto_receive = false;
    edit_.srv_on = false;
    edit_.ob_on = false;
    fill_form();
    reload_list();
}

void AccountsView::fill_form() {
    loading_form_ = true;
    const bool fresh = is_new();
    const QString nm = qs(edit_.name);
    f_title_->setText((fresh && nm.isEmpty()) ? QCoreApplication::translate("calldesk", "新建线路")
                                             : (nm.isEmpty() ? QCoreApplication::translate("calldesk", "未命名线路") : nm));
    set_chip(f_type_chip_, type_label(edit_.type), type_chip_kind(edit_.type));
    select_data(f_type_, qs(edit_.type));
    f_display_->setEditText(qs(edit_.display));
    f_user_->setEditText(qs(edit_.username));
    f_pass_->clear();
    f_pass_->setPlaceholderText(fresh ? QCoreApplication::translate("calldesk", "输入 SIP 认证密码")
                                      : QCoreApplication::translate("calldesk", "已保存，输入以修改"));
    f_domain_->setEditText(qs(edit_.domain));
    f_server_->setText(qs(edit_.server));
    select_data(f_transport_, qs(sip::to_string(edit_.transport)));
    select_data(f_srtp_, qs(sip::to_string(edit_.srtp)));
    f_reg_->setValue(edit_.reg_expires);
    f_keep_->setValue(edit_.keepalive);
    f_stun_->setText(qs(edit_.stun));
    f_srv_on_->set_checked_silent(edit_.srv_on);
    f_srv_domain_->setText(qs(edit_.srv_domain));
    select_data(f_srv_mode_, qs(sip::to_string(edit_.srv_mode)));
    f_ob_on_->set_checked_silent(edit_.ob_on);
    f_outbound_->setText(qs(edit_.ob_proxy));
    select_data(f_ob_auth_, qs(sip::to_string(edit_.ob_auth)));
    select_data(f_ob_media_, qs(sip::to_string(edit_.ob_media)));
    f_ob_user_->setText(qs(edit_.ob_username));
    if (f_ob_user_wrap_) f_ob_user_wrap_->setVisible(edit_.ob_auth == sip::ProxyAuth::Separate);
    f_prefix_->setEditText(qs(edit_.prefix));
    select_data(f_conc_, edit_.max_concurrency);
    f_auto_answer_->set_checked_silent(edit_.auto_answer);
    f_ai_auto_->set_checked_silent(edit_.ai_auto_receive);
    f_enabled_->set_checked_silent(fresh ? true : edit_.enabled);
    codec_index_ = 0;
    rebuild_codecs();
    loading_form_ = false;
    set_form_enabled(true);
    update_header_status();
}

void AccountsView::collect() {
    edit_.name = ss(f_name_->text().trimmed());
    edit_.display = ss(f_display_->currentText().trimmed());
    edit_.username = ss(f_user_->currentText().trimmed());
    edit_.domain = ss(f_domain_->currentText().trimmed());
    edit_.server = ss(f_server_->text().trimmed());
    edit_.transport = sip::transport_from_string(ss(f_transport_->currentData().toString()));
    edit_.srtp = sip::srtp_from_string(ss(f_srtp_->currentData().toString()));
    edit_.reg_expires = f_reg_->value();
    edit_.keepalive = f_keep_->value();
    edit_.stun = ss(f_stun_->text().trimmed());
    edit_.srv_on = f_srv_on_->isChecked();
    edit_.srv_domain = ss(f_srv_domain_->text().trimmed());
    edit_.srv_mode = sip::srv_mode_from_string(ss(f_srv_mode_->currentData().toString()));
    edit_.ob_on = f_ob_on_->isChecked();
    edit_.ob_proxy = ss(f_outbound_->text().trimmed());
    edit_.ob_auth = sip::proxy_auth_from_string(ss(f_ob_auth_->currentData().toString()));
    edit_.ob_media = sip::proxy_media_from_string(ss(f_ob_media_->currentData().toString()));
    edit_.ob_username = ss(f_ob_user_->text().trimmed());
    edit_.prefix = ss(f_prefix_->currentText().trimmed());
    edit_.max_concurrency = f_conc_->currentData().toInt();
    edit_.auto_answer = f_auto_answer_->isChecked();
    edit_.ai_auto_receive = f_ai_auto_->isChecked();
    edit_.enabled = f_enabled_->isChecked();
}

void AccountsView::set_form_enabled(bool on) {
    const QList<QWidget*> ws = {f_name_,     f_type_,      f_display_,     f_user_,       f_pass_,
                                f_domain_,   f_server_,    f_transport_,   f_srtp_,       f_reg_,
                                f_keep_,     f_stun_,      f_srv_on_,      f_srv_domain_, f_srv_mode_,
                                f_ob_on_,    f_outbound_,  f_ob_auth_,     f_ob_media_,   f_ob_user_,
                                f_prefix_,   f_conc_,      f_auto_answer_, f_ai_auto_,    f_enabled_,
                                codec_box_,  codec_up_,    codec_down_};
    for (QWidget* w : ws) {
        if (w) w->setEnabled(on);
    }
    if (codec_box_) {
        const auto buttons = codec_box_->findChildren<QPushButton*>();
        for (QPushButton* b : buttons) b->setEnabled(on);
    }
}

void AccountsView::apply_codec_label() { rebuild_codecs(); }

void AccountsView::rebuild_codecs() {
    if (!codec_box_) return;
    auto* lay = qobject_cast<QHBoxLayout*>(codec_box_->layout());
    if (!lay) return;
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    if (edit_.codecs.empty()) {
        lay->addWidget(label(QCoreApplication::translate("calldesk", "未配置编码"), 11, 400, "#8B99AD", codec_box_));
        return;
    }
    for (int i = 0; i < static_cast<int>(edit_.codecs.size()); ++i) {
        auto* b = new QPushButton(QStringLiteral("%1  %2").arg(i + 1).arg(codec_label(edit_.codecs[static_cast<size_t>(i)])),
                                  codec_box_);
        b->setProperty("codecChip", true);
        b->setCheckable(true);
        b->setChecked(i == codec_index_);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(28);
        connect(b, &QPushButton::clicked, this, [this, i]() {
            codec_index_ = i;
            rebuild_codecs();
        });
        lay->addWidget(b);
    }
}

void AccountsView::update_header_status() {
    if (new_mode_) {
        f_title_->setText(edit_.name.empty() ? QCoreApplication::translate("calldesk", "新建线路") : qs(edit_.name));
        set_chip(f_type_chip_, type_label(edit_.type), type_chip_kind(edit_.type));
        set_chip(f_status_, QCoreApplication::translate("calldesk", "未保存"), "gray");
        f_sub_->setText(QCoreApplication::translate("calldesk", "填写线路参数并保存后开始注册"));
        f_sub_->setToolTip(f_sub_->text());
        btn_default_->setEnabled(false);
        btn_default_->setText(QCoreApplication::translate("calldesk", "设为默认外呼线路"));
        btn_test_->setEnabled(false);
        btn_delete_->setEnabled(false);
        return;
    }
    if (editing_id_.empty()) return;

    sip::Account cur;
    const bool found = ctrl_->accounts().get(editing_id_, cur);
    const bool is_default = found && cur.is_default_outbound;

    f_title_->setText(edit_.name.empty() ? (found ? qs(cur.name) : QCoreApplication::translate("calldesk", "未命名线路"))
                                         : qs(edit_.name));
    set_chip(f_type_chip_, type_label(edit_.type), type_chip_kind(edit_.type));

    const sip::RegRuntime rt = ctrl_->sip().registration(editing_id_);
    const bool enabled = edit_.enabled;
    if (!enabled || rt.state == sip::RegState::Disabled) {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "未启用"), "gray");
        f_sub_->setText(QCoreApplication::translate("calldesk", "线路未启用，不发起注册"));
    } else if (rt.state == sip::RegState::Registered) {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "● 已注册"), "green");
        QString sub = rt.registered_at_ms > 0
                          ? QCoreApplication::translate("calldesk", "上次注册 %1").arg(fmt_record_time(rt.registered_at_ms, QDateTime::currentMSecsSinceEpoch()))
                          : QCoreApplication::translate("calldesk", "已注册");
        if (rt.last_rtt_ms >= 0) sub += QCoreApplication::translate("calldesk", " · 响应 %1ms").arg(rt.last_rtt_ms);
        f_sub_->setText(sub);
    } else if (rt.state == sip::RegState::Registering) {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "注册中…"), "amber");
        f_sub_->setText(QCoreApplication::translate("calldesk", "正在发起 REGISTER 注册"));
    } else if (rt.state == sip::RegState::Failed) {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "注册失败"), "red");
        QString detail = qs(rt.last_error.empty() ? rt.reason : rt.last_error);
        if (detail.isEmpty()) detail = QCoreApplication::translate("calldesk", "请检查服务器地址、账号与密码");
        if (rt.code > 0) detail = QStringLiteral("SIP %1 · %2").arg(rt.code).arg(detail);
        f_sub_->setText(detail);
    } else if (rt.state == sip::RegState::Expired) {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "注册已过期"), "red");
        f_sub_->setText(QCoreApplication::translate("calldesk", "注册有效期已过，正在重新注册…"));
    } else {
        set_chip(f_status_, QCoreApplication::translate("calldesk", "未启用"), "gray");
        f_sub_->setText(QCoreApplication::translate("calldesk", "线路未启用，不发起注册"));
    }

    if (is_default) {
        btn_default_->setText(QCoreApplication::translate("calldesk", "已设为默认外呼线路"));
        btn_default_->setEnabled(false);
        btn_default_->setToolTip(QCoreApplication::translate("calldesk", "当前已是默认外呼线路"));
    } else {
        btn_default_->setText(QCoreApplication::translate("calldesk", "设为默认外呼线路"));
        btn_default_->setEnabled(found && cur.enabled);
        btn_default_->setToolTip(cur.enabled ? QCoreApplication::translate("calldesk", "设为默认外呼线路")
                                             : QCoreApplication::translate("calldesk", "线路未启用，启用后才能设为默认"));
    }
    btn_test_->setEnabled(true);
    btn_delete_->setEnabled(!is_default);
    btn_delete_->setToolTip(is_default ? QCoreApplication::translate("calldesk", "默认外呼线路不可删除，请先将其他线路设为默认")
                                       : QCoreApplication::translate("calldesk", "删除当前线路"));
    f_sub_->setToolTip(f_sub_->text());
}

int AccountsView::reg_state_of(const std::string& id) const {
    return static_cast<int>(ctrl_->sip().registration(id).state);
}

}  // namespace calldesk::ui
