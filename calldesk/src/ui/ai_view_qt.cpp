// SPDX-License-Identifier: GPL-3.0-or-later
// AI 接入：服务状态 Hero / 连接生命周期 / 自动策略（转人工目标、兜底号码、触发条件）/ RTVI 事件说明 /
// 语音与应答 / 适配器连接配置（地址、Agent ID、API Key、采样率、帧长）
#include <QAbstractButton>
#include <QComboBox>
#include <QDateTime>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

namespace {

void select_data(QComboBox* cb, const QVariant& data) {
    const int idx = cb->findData(data);
    if (idx >= 0) cb->setCurrentIndex(idx);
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

QFrame* kpi_box(const QString& caption, QLabel*& out_value, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("kpi", true);
    auto* v = new QVBoxLayout(f);
    v->setContentsMargins(11, 8, 11, 8);
    v->setSpacing(1);
    out_value = label(QStringLiteral("—"), 16, 600, "#16233A", f);
    v->addWidget(out_value);
    v->addWidget(label(caption, 10, 400, "#8577B5", f));
    return f;
}

QFrame* kv_row(const QString& key, QLabel*& out_value, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("kvRow", true);
    f->setFixedHeight(34);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(12);
    auto* k = label(key, 12, 400, "#5A6B83", f);
    k->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    h->addWidget(k);
    out_value = label(QString(), 12, 500, "#2C3D55", f);
    out_value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    out_value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    out_value->setMinimumWidth(0);
    h->addWidget(out_value, 1);
    return f;
}

QFrame* kv_static(const QString& key, const QString& value, QWidget* parent, bool pill = true) {
    auto* f = new QFrame(parent);
    f->setProperty("kvRow", true);
    f->setMinimumHeight(34);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(12);
    h->addWidget(label(key, 12, 400, "#5A6B83", f));
    h->addStretch(1);
    auto* v = new QLabel(value, f);
    if (pill) {
        v->setStyleSheet(QStringLiteral(
            "background:#F2F5FB; color:#3E4F80; border-radius:5px; padding:2px 6px; "
            "font-family:'SF Mono', Menlo, Consolas, monospace; font-size:11px;"));
    } else {
        v->setStyleSheet(QStringLiteral("color:#2C3D55; font-size:12px; font-weight:500; background:transparent;"));
    }
    h->addWidget(v);
    return f;
}

QFrame* life_box(const QString& num, const QString& title, const QString& desc, bool closing,
                 QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("life", true);
    auto* v = new QVBoxLayout(f);
    v->setContentsMargins(11, 9, 11, 9);
    v->setSpacing(4);
    auto* h = new QHBoxLayout();
    h->setSpacing(6);
    auto* n = new QLabel(num, f);
    n->setObjectName("lifeNum");
    n->setProperty("close", closing);
    n->setFixedSize(17, 17);
    n->setAlignment(Qt::AlignCenter);
    h->addWidget(n);
    h->addWidget(label(title, 12, 600, "#3B4C66", f));
    h->addStretch(1);
    v->addLayout(h);
    auto* d = label(desc, 11, 400, "#5D6E86", f);
    d->setWordWrap(true);
    v->addWidget(d);
    return f;
}

QFrame* switch_row(const QString& title, const QString& desc, Switch* sw, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("srRow", true);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(0, 9, 0, 9);
    h->setSpacing(14);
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

QFrame* soft_switch_box(const QString& title, const QString& desc, Switch* sw, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("soft", true);
    auto* h = new QHBoxLayout(f);
    h->setContentsMargins(12, 9, 12, 9);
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

QString rate_text(int hz) {
    if (hz <= 0) return QStringLiteral("—");
    if (hz % 1000 == 0) return QString::number(hz / 1000);
    return QString::number(hz / 1000.0, 'f', 1);
}

}  // namespace

AiView::AiView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll);
    auto* root = new QHBoxLayout(content);
    root->setContentsMargins(22, 20, 22, 20);
    root->setSpacing(16);

    auto* left_col = new QVBoxLayout();
    left_col->setSpacing(16);
    auto* right_col = new QVBoxLayout();
    right_col->setSpacing(16);
    root->addLayout(left_col, 27);
    root->addLayout(right_col, 23);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    // ================= 左列：Hero =================
    auto* hero = card(content);
    hero->setObjectName("aiHero");
    hero->setProperty("hero", true);
    hero->setProperty("idle", true);
    auto* hv = new QVBoxLayout(hero);
    hv->setContentsMargins(18, 17, 18, 17);
    hv->setSpacing(0);

    auto* top = new QHBoxLayout();
    top->setSpacing(12);
    auto* orb = new QLabel(QStringLiteral("✦"), hero);
    orb->setObjectName("connOrb");
    orb->setProperty("idle", true);
    orb->setAlignment(Qt::AlignCenter);
    orb->setFixedSize(44, 44);
    top->addWidget(orb);
    auto* tv = new QVBoxLayout();
    tv->setSpacing(3);
    auto* trow = new QHBoxLayout();
    trow->setSpacing(8);
    hero_title_ = label(QStringLiteral("AI 服务按需连接"), 15, 600, "#16233A", hero);
    hero_chip_ = chip(QStringLiteral("空闲 · 未连接"), "gray", hero);
    trow->addWidget(hero_title_);
    trow->addWidget(hero_chip_);
    trow->addStretch(1);
    tv->addLayout(trow);
    hero_sub_ = label(QStringLiteral("收到来电并应答时才建立 WebSocket，挂断或转接后自动断开"), 11, 400,
                      "#6B5CAD", hero);
    hero_sub_->setWordWrap(true);
    tv->addWidget(hero_sub_);
    top->addLayout(tv, 1);
    btn_test_ = btn(QStringLiteral("测试连接"), "ghost", hero);
    btn_test_->setFixedHeight(32);
    btn_test_->setFocusPolicy(Qt::NoFocus);
    top->addWidget(btn_test_, 0, Qt::AlignTop);
    hv->addLayout(top);

    auto* kpi_wrap = new QWidget(hero);
    auto* kp = new QHBoxLayout(kpi_wrap);
    kp->setContentsMargins(0, 13, 0, 0);
    kp->setSpacing(8);
    kp->addWidget(kpi_box(QStringLiteral("当前 WebSocket 连接"), kpi_conn_, kpi_wrap), 1);
    kp->addWidget(kpi_box(QStringLiteral("当前并发会话"), kpi_sess_, kpi_wrap), 1);
    kp->addWidget(kpi_box(QStringLiteral("最近往返延迟"), kpi_lat_, kpi_wrap), 1);
    hv->addWidget(kpi_wrap);
    hv->addSpacing(10);

    kv_endpoint_ = nullptr;
    hv->addWidget(kv_row(QStringLiteral("接口地址"), kv_endpoint_, hero));
    {
        QFont mono(QStringLiteral("Menlo"));
        mono.setStyleHint(QFont::Monospace);
        mono.setPixelSize(11);
        kv_endpoint_->setFont(mono);
        kv_endpoint_->setStyleSheet(QStringLiteral("font-family:'SF Mono', Menlo, Consolas, monospace; font-size:11px; font-weight:500; color:#2C3D55; background:transparent;"));
        kv_endpoint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    hv->addWidget(kv_row(QStringLiteral("Agent"), kv_agent_, hero));
    hv->addWidget(kv_row(QStringLiteral("鉴权方式"), kv_auth_, hero));
    hv->addWidget(kv_row(QStringLiteral("连接生命周期"), kv_lifecycle_, hero));
    hv->addWidget(kv_row(QStringLiteral("断线重连"), kv_reconnect_, hero));
    hv->addWidget(kv_row(QStringLiteral("音频格式"), kv_audio_, hero));
    left_col->addWidget(hero);

    // ================= 左列：连接生命周期 =================
    {
        auto* c = card(content);
        auto* v = new QVBoxLayout(c);
        v->setContentsMargins(18, 16, 18, 16);
        v->setSpacing(10);
        auto* h = new QHBoxLayout();
        h->setSpacing(8);
        h->addWidget(label(QStringLiteral("连接生命周期"), 13, 600, "#16233A", c));
        h->addStretch(1);
        h->addWidget(chip(QStringLiteral("按需建立 · 用完即断"), "purple", c));
        v->addLayout(h);
        auto* g = new QGridLayout();
        g->setHorizontalSpacing(8);
        g->setVerticalSpacing(8);
        g->addWidget(life_box(QStringLiteral("1"), QStringLiteral("呼入应答"),
                              QStringLiteral("收到 INVITE 并应答后，按需建立 WebSocket 并完成鉴权握手。"),
                              false, c),
                     0, 0);
        g->addWidget(life_box(QStringLiteral("2"), QStringLiteral("通话中保持"),
                              QStringLiteral("仅当前通话保持 1 条连接，双向传输 PCM16 音频与转写、打断等会话事件。"),
                              false, c),
                     0, 1);
        g->addWidget(life_box(QStringLiteral("3"), QStringLiteral("挂断 / 转接"),
                              QStringLiteral("通话挂断或转接移出本机后，立即结束会话并主动关闭 WebSocket 连接。"),
                              true, c),
                     1, 0);
        g->addWidget(life_box(QStringLiteral("4"), QStringLiteral("空闲不保持"),
                              QStringLiteral("空闲时不建立也不保留任何 AI 连接，不占用并发配额与带宽，等待下次呼叫触发。"),
                              false, c),
                     1, 1);
        g->setColumnStretch(0, 1);
        g->setColumnStretch(1, 1);
        v->addLayout(g);
        auto* hint = label(QStringLiteral("人工外呼默认不建立 AI 连接；通话中点击「AI 接管」时再按需建立。"), 11, 400,
                           "#8B99AD", c);
        hint->setWordWrap(true);
        v->addWidget(hint);
        left_col->addWidget(c);
    }

    // ================= 左列：自动策略 =================
    {
        auto* c = card(content);
        auto* v = new QVBoxLayout(c);
        v->setContentsMargins(18, 16, 18, 16);
        v->setSpacing(4);
        auto* h = new QHBoxLayout();
        h->addWidget(label(QStringLiteral("自动策略"), 13, 600, "#16233A", c));
        h->addStretch(1);
        h->addWidget(label(QStringLiteral("实时生效"), 11, 400, "#8B99AD", c));
        v->addLayout(h);

        sw_auto_answer_ = new Switch(c);
        sw_auto_answer_->set_ai(true);
        sw_allow_takeover_ = new Switch(c);
        sw_timeout_ = new Switch(c);
        sw_pause_hold_ = new Switch(c);
        sw_prompt_ = new Switch(c);
        v->addWidget(switch_row(QStringLiteral("AI 自动接听来电"),
                                QStringLiteral("呼入接通后由 AI 接管，坐席无需手动应答"), sw_auto_answer_, c));
        v->addWidget(switch_row(QStringLiteral("允许人工随时接管"),
                                QStringLiteral("通话中坐席点击「转人工接管」即可即时切换"), sw_allow_takeover_, c));
        v->addWidget(switch_row(QStringLiteral("AI 超时无响应时转人工"),
                                QStringLiteral("等待 AI 回复超过 6 秒，按下方转人工目标自动转接"), sw_timeout_, c));
        v->addWidget(switch_row(QStringLiteral("保持通话时暂停 AI 播报"),
                                QStringLiteral("客户处于等待音乐时，不发送 AI 音频"), sw_pause_hold_, c));

        // 转人工目标
        auto* hb = new QFrame(c);
        hb->setObjectName("handoverBox");
        hb->setStyleSheet(QStringLiteral("QFrame#handoverBox { background:#FAFBFD; border:1px solid #E9EEF6; border-radius:12px; }"));
        auto* hbv = new QVBoxLayout(hb);
        hbv->setContentsMargins(14, 12, 14, 12);
        hbv->setSpacing(10);
        auto* hh = new QHBoxLayout();
        hh->setSpacing(6);
        hh->addWidget(label(QStringLiteral("转人工目标"), 12, 600, "#3B4C66", hb));
        hh->addStretch(1);
        hh->addWidget(chip(QStringLiteral("AI 需要时自动转接"), "purple", hb));
        hbv->addLayout(hh);

        auto* hg = new QGridLayout();
        hg->setHorizontalSpacing(12);
        hg->setVerticalSpacing(10);
        handover_target_ = new QComboBox(hb);
        hg->addWidget(
            form_field(QStringLiteral("默认转人工目标"), handover_target_,
                       QStringLiteral("AI 无法处理、客户要求转人工或超时时转接到该分机 / 队列；候选人为「联系人 → 同事」中开启「可接 AI 转人工」的联系人。AI 也可在对话中通过 Client Tool transfer_to_contact 转给联系人"),
                       hb),
            0, 0, 1, 2);
        fallback_ = new QLineEdit(hb);
        fallback_->setPlaceholderText(QStringLiteral("138 0017 6600"));
        hg->addWidget(form_field(QStringLiteral("兜底号码"), fallback_,
                                 QStringLiteral("目标分机全忙或 20 秒无人接听时转接此号码（可填手机号 / 值班手机）"), hb),
                      1, 0, 1, 2);

        auto* tgers_wrap = new QWidget(hb);
        auto* tgv = new QVBoxLayout(tgers_wrap);
        tgv->setContentsMargins(0, 0, 0, 0);
        tgv->setSpacing(5);
        tgv->addWidget(label(QStringLiteral("触发转人工的条件"), 11, 500, "#5C6D85", tgers_wrap));
        auto* tgg = new QGridLayout();
        tgg->setHorizontalSpacing(8);
        tgg->setVerticalSpacing(8);
        struct Td {
            const char* key;
            const char* label;
        };
        static const Td tds[4] = {{"ask", "客户主动要求转人工"},
                                  {"low", "AI 无法处理"},
                                  {"timeout", "AI 超时 6 秒无响应"},
                                  {"barge", "连续 2 次被打断"}};
        for (int i = 0; i < 4; ++i) {
            auto* b = new QPushButton(QString::fromUtf8(tds[i].label), tgers_wrap);
            b->setProperty("kind", "chip");
            b->setProperty("tgKey", QString::fromUtf8(tds[i].key));
            b->setCheckable(true);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            b->setFixedHeight(28);
            connect(b, &QPushButton::clicked, this, [this, b]() {
                if (loading_) return;
                bool any = false;
                for (QPushButton* x : triggers_) {
                    if (x->isChecked()) any = true;
                }
                if (!any) {
                    b->setChecked(true);
                    host_->toast(QStringLiteral("至少保留一个触发转人工的条件"), true);
                    return;
                }
                Json arr = Json::array();
                for (QPushButton* x : triggers_) {
                    if (x->isChecked()) arr.push_back(ss(x->property("tgKey").toString()));
                }
                std::string err;
                if (!ctrl_->settings().set("ai.handover_triggers", arr, &err)) {
                    host_->toast(QStringLiteral("保存设置失败：%1").arg(qs(err)), true);
                    return;
                }
                ctrl_->on_settings_changed("ai");
            });
            triggers_.append(b);
            tgg->addWidget(b, i / 2, i % 2);
        }
        tgg->setColumnStretch(0, 1);
        tgg->setColumnStretch(1, 1);
        tgv->addLayout(tgg);
        hg->addWidget(tgers_wrap, 2, 0, 1, 2);
        hg->addWidget(soft_switch_box(QStringLiteral("转接前播报提示"),
                                      QStringLiteral("转接前向客户播报「正在为您转接人工坐席，请稍候」"),
                                      sw_prompt_, hb),
                      3, 0, 1, 2);
        hg->setColumnStretch(0, 1);
        hg->setColumnStretch(1, 1);
        hbv->addLayout(hg);
        v->addSpacing(8);
        v->addWidget(hb);
        left_col->addWidget(c);
    }

    // ================= 左列：RTVI 事件与 Client Tools =================
    {
        auto* c = card(content);
        auto* v = new QVBoxLayout(c);
        v->setContentsMargins(18, 16, 18, 16);
        v->setSpacing(4);
        auto* h = new QHBoxLayout();
        h->addWidget(label(QStringLiteral("RTVI 事件与 Client Tools"), 13, 600, "#16233A", c));
        h->addStretch(1);
        h->addWidget(chip(QStringLiteral("客户端 ↔ AI 适配器"), "outline", c));
        v->addLayout(h);
        v->addSpacing(4);
        v->addWidget(kv_static(QStringLiteral("握手"), QStringLiteral("ws.open → client-ready → bot-ready"), c));
        v->addWidget(kv_static(QStringLiteral("注册工具"), QStringLiteral("client-tools.replace"), c));
        v->addWidget(kv_static(QStringLiteral("首句触发"), QStringLiteral("send-text \"Hello!\" → 下行音频"), c));
        v->addWidget(kv_static(QStringLiteral("实时转写"), QStringLiteral("user-transcription · bot-transcription"), c));
        v->addWidget(kv_static(QStringLiteral("打断（Barge-in）"), QStringLiteral("user-started-speaking → 停播并清队列"), c));
        v->addWidget(kv_static(QStringLiteral("工具调用"), QStringLiteral("llm-function-call → llm-function-call-result"), c));
        v->addWidget(kv_static(QStringLiteral("挂断 / 转接关闭"), QStringLiteral("call.ended | call.transferred → ws.close"), c));

        auto* sec = label(QStringLiteral("Client Tools（AI 可调用）"), 11, 600, "#7C8CA2", c);
        v->addSpacing(8);
        v->addWidget(sec);
        auto* chips = new QHBoxLayout();
        chips->setSpacing(6);
        chips->addWidget(chip(QStringLiteral("transfer_to_human · 转默认目标"), "purple", c));
        chips->addWidget(chip(QStringLiteral("transfer_to_contact · 转联系人"), "purple", c));
        chips->addWidget(chip(QStringLiteral("transfer_to_extension · 指定分机"), "outline", c));
        chips->addWidget(chip(QStringLiteral("hang_up_call · 挂断"), "outline", c));
        chips->addStretch(1);
        v->addLayout(chips);
        auto* hint = label(QStringLiteral("transfer_to_contact 仅可转给「联系人 → 同事」中开启「可接 AI 转人工」的联系人（分机 / 队列 / 手机号）；AI 按姓名或分机号发起，客户端校验后执行转接，未命中则回 rejected 并由 AI 继续接待。"),
                           11, 400, "#8B99AD", c);
        hint->setWordWrap(true);
        v->addSpacing(6);
        v->addWidget(hint);
        left_col->addWidget(c);
    }
    left_col->addStretch(1);

    // ================= 右列：语音与应答 =================
    {
        auto* c = card(content);
        auto* v = new QVBoxLayout(c);
        v->setContentsMargins(18, 16, 18, 16);
        v->setSpacing(10);
        auto* h = new QHBoxLayout();
        h->addWidget(label(QStringLiteral("语音与应答"), 13, 600, "#16233A", c));
        h->addStretch(1);
        h->addWidget(label(QStringLiteral("全局默认，可按线路覆盖"), 11, 400, "#8B99AD", c));
        v->addLayout(h);

        auto* g = new QGridLayout();
        g->setHorizontalSpacing(14);
        g->setVerticalSpacing(12);
        voice_ = new QComboBox(c);
        voice_->addItem(QStringLiteral("晓晴 · 温和女声"), QStringLiteral("xiaoqing"));
        voice_->addItem(QStringLiteral("云舟 · 沉稳男声"), QStringLiteral("yunzhou"));
        voice_->addItem(QStringLiteral("小栖 · 亲切女声"), QStringLiteral("xiaoqi"));
        lang_ = new QComboBox(c);
        lang_->addItem(QStringLiteral("普通话（自动中英混识）"), QStringLiteral("zh-CN"));
        lang_->addItem(QStringLiteral("粤语"), QStringLiteral("yue-HK"));
        lang_->addItem(QStringLiteral("English"), QStringLiteral("en-US"));
        welcome_ = new QLineEdit(c);
        welcome_->setMaxLength(160);
        welcome_->setPlaceholderText(QStringLiteral("AI 接听后首句播报"));
        barge_ = new QComboBox(c);
        barge_->addItem(QStringLiteral("停止播报并继续聆听"), QStringLiteral("listen"));
        barge_->addItem(QStringLiteral("停止播报并转人工"), QStringLiteral("to_human"));
        max_conc_ = new QSpinBox(c);
        max_conc_->setRange(1, 50);
        max_conc_->setValue(20);

        g->addWidget(form_field(QStringLiteral("AI 音色"), voice_, QString(), c), 0, 0);
        g->addWidget(form_field(QStringLiteral("识别语言"), lang_, QString(), c), 0, 1);
        g->addWidget(form_field(QStringLiteral("欢迎语（AI 接听后首句播报）"), welcome_, QString(), c), 1, 0, 1, 2);

        auto* sens = new QWidget(c);
        auto* sv = new QVBoxLayout(sens);
        sv->setContentsMargins(0, 0, 0, 0);
        sv->setSpacing(5);
        sv->addWidget(label(QStringLiteral("打断灵敏度"), 11, 500, "#5C6D85", sens));
        auto* sh = new QHBoxLayout();
        sh->setSpacing(10);
        sh->addWidget(label(QStringLiteral("迟钝"), 11, 400, "#8B99AD", sens));
        sensitivity_ = new QSlider(Qt::Horizontal, sens);
        sensitivity_->setRange(0, 100);
        sensitivity_->setValue(55);
        sensitivity_->setFocusPolicy(Qt::StrongFocus);
        sh->addWidget(sensitivity_, 1);
        sh->addWidget(label(QStringLiteral("灵敏"), 11, 400, "#8B99AD", sens));
        sensitivity_label_ = label(QStringLiteral("中等"), 11, 500, "#4A5C76", sens);
        sensitivity_label_->setFixedWidth(52);
        sensitivity_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        sh->addWidget(sensitivity_label_);
        sv->addLayout(sh);
        g->addWidget(sens, 2, 0, 1, 2);

        g->addWidget(form_field(QStringLiteral("被打断后处理"), barge_, QString(), c), 3, 0);
        g->addWidget(form_field(QStringLiteral("AI 并发会话上限"), max_conc_, QString(), c), 3, 1);
        g->setColumnStretch(0, 1);
        g->setColumnStretch(1, 1);
        v->addLayout(g);

        auto* btns = new QHBoxLayout();
        btns->setSpacing(8);
        btns->addStretch(1);
        auto* preview_btn = btn(QStringLiteral("试听语音"), "ghost", c);
        preview_btn->setFocusPolicy(Qt::NoFocus);
        auto* save_btn = btn(QStringLiteral("保存设置"), "ai", c);
        save_btn->setFocusPolicy(Qt::NoFocus);
        btns->addWidget(preview_btn);
        btns->addWidget(save_btn);
        v->addLayout(btns);

        connect(sensitivity_, &QSlider::valueChanged, this, [this](int v) {
            if (!sensitivity_label_) return;
            sensitivity_label_->setText(v <= 35 ? QStringLiteral("迟钝")
                                                : (v <= 70 ? QStringLiteral("中等") : QStringLiteral("灵敏")));
        });
        connect(preview_btn, &QPushButton::clicked, this, [this]() {
            test_toast_pending_ = true;
            ctrl_->begin_ai_preview();
            poll_test();
        });
        connect(save_btn, &QPushButton::clicked, this, [this]() { save_voice(); });
        right_col->addWidget(c);
    }

    // ================= 右列：适配器连接 =================
    {
        auto* c = card(content);
        auto* v = new QVBoxLayout(c);
        v->setContentsMargins(18, 16, 18, 16);
        v->setSpacing(10);
        auto* h = new QHBoxLayout();
        h->addWidget(label(QStringLiteral("适配器连接"), 13, 600, "#16233A", c));
        h->addStretch(1);
        h->addWidget(chip(QStringLiteral("Pipecat Realtime"), "purple", c));
        v->addLayout(h);

        auto* g = new QGridLayout();
        g->setHorizontalSpacing(14);
        g->setVerticalSpacing(12);
        endpoint_ = new QLineEdit(c);
        endpoint_->setProperty("mono", "true");
        endpoint_->setPlaceholderText(QStringLiteral("wss://platform.example.com/api/v1/pipecat/realtime"));
        agent_ = new QLineEdit(c);
        agent_->setProperty("mono", "true");
        agent_->setPlaceholderText(QStringLiteral("Agent UUID，如 4dd560c2-dacb-4f62-9009-545ea2e63984"));
        key_ = new QLineEdit(c);
        key_->setEchoMode(QLineEdit::Password);
        key_->setMaxLength(256);
        key_->setPlaceholderText(QStringLiteral("输入 API Key（sk-…）"));
        sample_up_ = new QComboBox(c);
        sample_up_->addItem(QStringLiteral("16 kHz（默认）"), 16000);
        sample_up_->addItem(QStringLiteral("8 kHz"), 8000);
        sample_down_ = new QComboBox(c);
        sample_down_->addItem(QStringLiteral("8 kHz（默认）"), 8000);
        sample_down_->addItem(QStringLiteral("16 kHz"), 16000);
        frame_ = new QComboBox(c);
        frame_->addItem(QStringLiteral("20 ms"), 20);
        frame_->addItem(QStringLiteral("40 ms"), 40);

        g->addWidget(form_field(QStringLiteral("AI 接入地址"), endpoint_,
                                QStringLiteral("填到 /api/v1/pipecat/realtime；客户端自动拼接 agent_id、enable_rtvi=true、上下行采样率与可选 room_number"),
                                c),
                     0, 0, 1, 2);
        g->addWidget(form_field(QStringLiteral("Agent ID"), agent_,
                                QStringLiteral("平台创建的 Agent UUID（必填），建立连接时作为 agent_id 传入"), c),
                     1, 0, 1, 2);
        g->addWidget(form_field(QStringLiteral("API Key"), key_,
                                QStringLiteral("请求头 Authorization: Bearer <API Key>（sk- 开头按 API Key 处理）；修改后在下次通话建立连接时生效"),
                                c),
                     2, 0, 1, 2);
        g->addWidget(form_field(QStringLiteral("上行采样率（客户 → AI）"), sample_up_, QString(), c), 3, 0);
        g->addWidget(form_field(QStringLiteral("下行采样率（AI → 客户）"), sample_down_, QString(), c), 3, 1);
        g->addWidget(form_field(QStringLiteral("帧长"), frame_, QString(), c), 4, 0);
        auto* save_wrap = new QWidget(c);
        auto* swl = new QVBoxLayout(save_wrap);
        swl->setContentsMargins(0, 0, 0, 0);
        swl->setSpacing(0);
        swl->addStretch(1);
        auto* conn_btn = btn(QStringLiteral("保存连接配置"), "ai", save_wrap);
        conn_btn->setFocusPolicy(Qt::NoFocus);
        swl->addWidget(conn_btn);
        g->addWidget(save_wrap, 4, 1);
        g->setColumnStretch(0, 1);
        g->setColumnStretch(1, 1);
        v->addLayout(g);

        auto* hint = label(QStringLiteral("API Key 以本机钥匙串 / DPAPI 加密存储，不上传云端；SIP 认证密码在「账号与线路」中配置，同样存入系统钥匙串。"),
                           11, 400, "#8B99AD", c);
        hint->setWordWrap(true);
        v->addWidget(hint);

        connect(conn_btn, &QPushButton::clicked, this, [this]() { save_connection(true); });
        right_col->addWidget(c);
    }
    right_col->addStretch(1);

    // ================= 信号 =================
    connect(btn_test_, &QPushButton::clicked, this, [this]() {
        if (ctrl_->ai_test_running()) return;
        if (!save_connection(false)) return;
        test_toast_pending_ = true;
        ctrl_->begin_ai_test();
        poll_test();
    });

    auto wire_switch = [this](Switch* sw, const char* key) {
        connect(sw, &QAbstractButton::toggled, this, [this, key](bool on) {
            if (loading_) return;
            std::string err;
            if (!ctrl_->settings().set(key, Json(on), &err)) {
                host_->toast(QStringLiteral("保存设置失败：%1").arg(qs(err)), true);
                return;
            }
            ctrl_->on_settings_changed("ai");
            host_->refresh_all();
        });
    };
    wire_switch(sw_auto_answer_, "ai.auto_answer_incoming");
    wire_switch(sw_allow_takeover_, "ai.allow_human_takeover");
    wire_switch(sw_timeout_, "ai.timeout_to_human");
    wire_switch(sw_pause_hold_, "ai.pause_tts_on_hold");
    wire_switch(sw_prompt_, "ai.handover_prompt");

    connect(handover_target_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        const QString ext = handover_target_->currentData().toString();
        if (ext.isEmpty()) return;
        if (ctrl_->settings().get_string("ai.handover_target", "8005") == ss(ext)) return;
        std::string err;
        if (!ctrl_->settings().set("ai.handover_target", Json(ss(ext)), &err)) {
            host_->toast(QStringLiteral("保存设置失败：%1").arg(qs(err)), true);
            return;
        }
        ctrl_->on_settings_changed("ai");
        host_->toast(QStringLiteral("默认转人工目标已更新为 %1").arg(handover_target_->currentText()));
        host_->refresh_all();
    });

    connect(fallback_, &QLineEdit::editingFinished, this, [this]() { on_fallback_edited(); });
}

void AiView::refresh() {
    refresh_hero();
    rebuild_handover_targets();
    if (!policy_ready_) {
        refresh_policy();
        policy_ready_ = true;
    }
    poll_test();
}

void AiView::refresh_hero() {
    const CallSnapshot snap = ctrl_->calls().snapshot();
    bool idle = true;
    QString title = QStringLiteral("AI 服务按需连接");
    QString sub = QStringLiteral("收到来电并应答时才建立 WebSocket，挂断或转接后自动断开");
    QString chip_text = QStringLiteral("空闲 · 未连接");
    const char* chip_kind = "gray";

    if (ctrl_->ai_test_running()) {
        idle = false;
        title = QStringLiteral("正在测试 AI 服务连接…");
        sub = QStringLiteral("正在建立 WebSocket 并等待 bot-ready 握手…");
        chip_text = QStringLiteral("测试中…");
        chip_kind = "amber";
    } else if (snap.active && snap.ws_connected) {
        idle = false;
        if (snap.ai_active) {
            title = QStringLiteral("AI 服务已连接");
            sub = QStringLiteral("WebSocket 已连接 · AI 正在接管当前通话并实时转写应答");
            chip_text = QStringLiteral("通话中 · AI 接管中");
            chip_kind = "green";
        } else {
            title = QStringLiteral("AI 服务已连接");
            sub = QStringLiteral("人工接管中 · WebSocket 保持连接用于实时转写");
            chip_text = QStringLiteral("通话中 · 实时转写中");
            chip_kind = "blue";
        }
    } else if (snap.active && snap.ws_requested) {
        idle = false;
        title = QStringLiteral("正在建立 AI 连接…");
        sub = QStringLiteral("已为当前通话按需建立 WebSocket 连接并等待握手…");
        chip_text = QStringLiteral("通话中 · 建连中");
        chip_kind = "amber";
    } else if (!ctrl_->ai().config_valid()) {
        idle = true;
        title = QStringLiteral("AI 服务未配置");
        sub = QStringLiteral("请先在「适配器连接」填写接入地址、Agent ID 与 API Key，保存后测试连接");
        chip_text = QStringLiteral("待配置");
        chip_kind = "amber";
    }

    hero_title_->setText(title);
    hero_sub_->setText(sub);
    set_chip(hero_chip_, chip_text, chip_kind);
    if (QWidget* hero = findChild<QWidget*>(QStringLiteral("aiHero"))) set_prop(hero, "idle", idle);
    if (QWidget* orb = findChild<QWidget*>(QStringLiteral("connOrb"))) set_prop(orb, "idle", idle);

    // KPI
    const int conn = (snap.active && snap.ws_connected) ? 1 : 0;
    const int cur = (snap.active && (snap.ai_active || snap.ws_requested)) ? 1 : 0;
    int max_conc = ctrl_->settings().get_int("ai.max_concurrency", 20);
    if (max_conc < 1) max_conc = 1;
    kpi_conn_->setText(QString::number(conn));
    kpi_sess_->setText(QStringLiteral("%1 / %2").arg(cur).arg(max_conc));
    const int lat = ctrl_->last_ai_latency_ms();
    kpi_lat_->setText(lat > 0 ? QStringLiteral("%1 ms").arg(lat) : QStringLiteral("—"));

    // KV
    const std::string endpoint = ctrl_->settings().get_string("ai.endpoint", "");
    kv_endpoint_->setText(endpoint.empty() ? QStringLiteral("未配置") : qs(endpoint));
    kv_endpoint_->setToolTip(qs(endpoint));

    const std::string agent = ctrl_->settings().get_string("ai.agent_id", "");
    if (agent.empty()) {
        kv_agent_->setText(QStringLiteral("未配置"));
    } else {
        const QString short_id = agent.size() > 8 ? qs(agent.substr(0, 8)) + QStringLiteral("…") : qs(agent);
        kv_agent_->setText(short_id + (rules::is_uuid(agent) ? QStringLiteral("（已配置）")
                                                             : QStringLiteral("（格式待校验）")));
    }
    kv_agent_->setToolTip(qs(agent));
    kv_auth_->setText(ctrl_->ai().has_api_key() ? QStringLiteral("API Key（Bearer）· 已配置")
                                                : QStringLiteral("未配置"));
    kv_lifecycle_->setText(QStringLiteral("来电应答时建立 · 挂断 / 转接后断开"));
    kv_lifecycle_->setToolTip(QStringLiteral("人工外呼默认不建立 AI 连接；通话中点击「AI 接管」时再按需建立"));
    const int reconn = ctrl_->settings().get_int("ai.ws_reconnect_max", 3);
    kv_reconnect_->setText(QStringLiteral("仅通话中自动重连 · 指数退避（最多 %1 次）").arg(reconn));
    const int up = ctrl_->settings().get_int("ai.sample_rate_up", 16000);
    const int down = ctrl_->settings().get_int("ai.sample_rate_down", 8000);
    const int frame = ctrl_->settings().get_int("ai.frame_ms", 20);
    kv_audio_->setText(QStringLiteral("WebSocket · 上行 PCM16 %1kHz / 下行 PCM16 %2kHz · %3ms / 帧")
                           .arg(rate_text(up), rate_text(down))
                           .arg(frame));

    if (btn_test_) {
        if (ctrl_->ai_test_running()) {
            btn_test_->setText(QStringLiteral("测试中…"));
            btn_test_->setEnabled(false);
        } else {
            btn_test_->setText(QStringLiteral("测试连接"));
            btn_test_->setEnabled(true);
        }
    }
}

void AiView::rebuild_handover_targets() {
    if (!handover_target_) return;
    const std::string saved = ctrl_->settings().get_string("ai.handover_target", "8005");
    QSignalBlocker blocker(handover_target_);
    handover_target_->clear();
    bool found = false;
    const auto targets = ctrl_->contacts().handover_targets();
    for (const auto& t : targets) {
        QString text = qs(t.ext) + QStringLiteral(" · ") + qs(t.name);
        if (t.builtin_queue) text += QStringLiteral("（技能组队列）");
        handover_target_->addItem(text, qs(t.ext));
        if (t.ext == saved) {
            handover_target_->setCurrentIndex(handover_target_->count() - 1);
            found = true;
        }
    }
    if (!found) {
        handover_target_->addItem(qs(saved) + QStringLiteral("（当前配置）"), qs(saved));
        handover_target_->setCurrentIndex(handover_target_->count() - 1);
    }
}

void AiView::refresh_policy() {
    loading_ = true;
    SettingsStore& s = ctrl_->settings();
    sw_auto_answer_->set_checked_silent(s.get_bool("ai.auto_answer_incoming", true));
    sw_allow_takeover_->set_checked_silent(s.get_bool("ai.allow_human_takeover", true));
    sw_timeout_->set_checked_silent(s.get_bool("ai.timeout_to_human", true));
    sw_pause_hold_->set_checked_silent(s.get_bool("ai.pause_tts_on_hold", true));
    sw_prompt_->set_checked_silent(s.get_bool("ai.handover_prompt", true));

    std::vector<std::string> keys;
    const Json tr = s.get("ai.handover_triggers");
    if (tr.is_array()) {
        for (const auto& it : tr.items()) keys.push_back(it.str());
    }
    for (QPushButton* b : triggers_) {
        const std::string k = ss(b->property("tgKey").toString());
        const bool on = keys.empty() || std::find(keys.begin(), keys.end(), k) != keys.end();
        b->setChecked(on);
    }

    const std::string stored_fb = s.get_string("ai.handover_fallback", "13800176600");
    fallback_->setText(qs(format_dial_display(stored_fb)));

    select_data(voice_, qs(s.get_string("ai.voice", "xiaoqing")));
    select_data(lang_, qs(s.get_string("ai.lang", "zh-CN")));
    welcome_->setText(qs(s.get_string("ai.welcome", "")));
    int sens = s.get_int("ai.barge_sensitivity", 55);
    if (sens < 0) sens = 0;
    if (sens > 100) sens = 100;
    sensitivity_->setValue(sens);
    sensitivity_label_->setText(sens <= 35 ? QStringLiteral("迟钝")
                                           : (sens <= 70 ? QStringLiteral("中等") : QStringLiteral("灵敏")));
    select_data(barge_, qs(s.get_string("ai.barge_action", "listen")));
    int mc = s.get_int("ai.max_concurrency", 20);
    if (mc < 1) mc = 1;
    if (mc > 50) mc = 50;
    max_conc_->setValue(mc);

    endpoint_->setText(qs(s.get_string("ai.endpoint", "")));
    endpoint_->setCursorPosition(0);
    agent_->setText(qs(s.get_string("ai.agent_id", "")));
    key_->clear();
    key_->setPlaceholderText(ctrl_->ai().has_api_key() ? QStringLiteral("已保存，输入以修改")
                                                       : QStringLiteral("输入 API Key（sk-…）"));
    select_data(sample_up_, s.get_int("ai.sample_rate_up", 16000));
    select_data(sample_down_, s.get_int("ai.sample_rate_down", 8000));
    select_data(frame_, s.get_int("ai.frame_ms", 20));
    loading_ = false;
}

bool AiView::save_connection(bool announce) {
    const std::string endpoint = ss(endpoint_->text().trimmed());
    const std::string agent_raw = ss(agent_->text().trimmed());
    const std::string key = ss(key_->text().trimmed());

    rules::Validation v = rules::validate_ai_endpoint(endpoint);
    if (!v.ok) {
        host_->toast(qs(v.message), true);
        return false;
    }
    v = rules::validate_agent_id(agent_raw);
    if (!v.ok) {
        host_->toast(qs(v.message), true);
        return false;
    }
    if (!key.empty()) {
        v = rules::validate_api_key(key);
        if (!v.ok) {
            host_->toast(qs(v.message), true);
            return false;
        }
    } else if (!ctrl_->ai().has_api_key()) {
        v = rules::validate_api_key(std::string());
        host_->toast(v.message.empty() ? QStringLiteral("请填写 API Key") : qs(v.message), true);
        return false;
    }

    SettingsStore& s = ctrl_->settings();
    std::string err;
    const bool ok = s.set("ai.endpoint", Json(endpoint), &err) &&
                    s.set("ai.agent_id", Json(rules::normalize_uuid(agent_raw)), &err) &&
                    s.set("ai.sample_rate_up", Json(sample_up_->currentData().toInt()), &err) &&
                    s.set("ai.sample_rate_down", Json(sample_down_->currentData().toInt()), &err) &&
                    s.set("ai.frame_ms", Json(frame_->currentData().toInt()), &err);
    if (!ok) {
        host_->toast(QStringLiteral("保存连接配置失败：%1").arg(qs(err)), true);
        return false;
    }
    if (!key.empty()) {
        if (!ctrl_->ai().set_api_key(key)) {
            host_->toast(QStringLiteral("API Key 保存失败：系统钥匙串不可用"), true);
            return false;
        }
        key_->clear();
    }
    key_->setPlaceholderText(ctrl_->ai().has_api_key() ? QStringLiteral("已保存，输入以修改")
                                                       : QStringLiteral("输入 API Key（sk-…）"));
    agent_->setText(qs(s.get_string("ai.agent_id", agent_raw)));
    ctrl_->on_settings_changed("ai");
    refresh_hero();
    if (announce) host_->toast(QStringLiteral("AI 连接配置已保存，下次通话建连时生效"));
    return true;
}

void AiView::save_voice() {
    SettingsStore& s = ctrl_->settings();
    const int sens = sensitivity_->value();
    int mc = max_conc_->value();
    const int clamped = rules::clamp_max_concurrency(mc);
    if (clamped != mc) {
        mc = clamped;
        max_conc_->setValue(mc);
    }
    std::string err;
    const bool ok = s.set("ai.voice", Json(ss(voice_->currentData().toString())), &err) &&
                    s.set("ai.lang", Json(ss(lang_->currentData().toString())), &err) &&
                    s.set("ai.welcome", Json(ss(welcome_->text().trimmed())), &err) &&
                    s.set("ai.barge_sensitivity", Json(sens), &err) &&
                    s.set("ai.barge_action", Json(ss(barge_->currentData().toString())), &err) &&
                    s.set("ai.max_concurrency", Json(mc), &err);
    if (!ok) {
        host_->toast(QStringLiteral("保存 AI 设置失败：%1").arg(qs(err)), true);
        return;
    }
    ctrl_->on_settings_changed("ai");
    host_->toast(QStringLiteral("AI 语音与应答设置已保存"));
    host_->refresh_all();
}

void AiView::on_fallback_edited() {
    if (loading_) return;
    QString raw = fallback_->text().trimmed();
    raw.remove(QRegularExpression(QStringLiteral("\\s+")));
    const std::string stored = ctrl_->settings().get_string("ai.handover_fallback", "13800176600");
    const rules::Validation v = rules::validate_fallback_phone(ss(raw));
    if (!v.ok) {
        host_->toast(QStringLiteral("兜底号码格式不正确，请填写手机号或值班手机"), true);
        loading_ = true;
        fallback_->setText(qs(format_dial_display(stored)));
        loading_ = false;
        return;
    }
    if (ss(raw) != stored) {
        std::string err;
        if (!ctrl_->settings().set("ai.handover_fallback", Json(ss(raw)), &err)) {
            host_->toast(QStringLiteral("保存设置失败：%1").arg(qs(err)), true);
            return;
        }
        ctrl_->on_settings_changed("ai");
    }
    loading_ = true;
    fallback_->setText(qs(format_dial_display(ss(raw))));
    loading_ = false;
}

void AiView::poll_test() {
    if (ctrl_->ai_test_running()) {
        btn_test_->setText(QStringLiteral("测试中…"));
        btn_test_->setEnabled(false);
        return;
    }
    btn_test_->setText(QStringLiteral("测试连接"));
    btn_test_->setEnabled(true);
    if (!test_toast_pending_) return;
    if (!ctrl_->ai_test_done()) return;
    const QString msg = qs(ctrl_->ai_test_message());
    const bool ok = ctrl_->ai_test_ok();
    QString text = msg;
    if (text.isEmpty()) {
        text = ok ? QStringLiteral("连接测试通过") : QStringLiteral("连接测试失败");
    }
    host_->toast(text, !ok);
    test_toast_pending_ = false;
    ctrl_->clear_ai_test();
    refresh_hero();
}

}  // namespace calldesk::ui
