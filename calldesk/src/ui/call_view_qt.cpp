// SPDX-License-Identifier: GPL-3.0-or-later
// 通话中视图：通话状态/计时/声波/媒体控制/线路信息 + AI 实时转写面板与离线占位
#include <QCoreApplication>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

CallView::CallView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    stack_ = new QStackedWidget(this);
    outer->addWidget(stack_);

    // ---------------- 空状态页 ----------------
    auto* empty = new QWidget(stack_);
    auto* el = new QVBoxLayout(empty);
    el->setAlignment(Qt::AlignCenter);
    el->setSpacing(10);
    auto* orb = new QLabel(QStringLiteral("◌"), empty);
    orb->setAlignment(Qt::AlignCenter);
    orb->setStyleSheet("font-size:44px; color:#B4C0D2; background:transparent;");
    el->addWidget(orb);
    empty_title_ = label(QCoreApplication::translate("calldesk", "当前没有通话"), 18, 600, "#33455F", empty);
    empty_title_->setAlignment(Qt::AlignCenter);
    el->addWidget(empty_title_);
    auto* es = label(QCoreApplication::translate("calldesk", "在「拨号工作台」输入号码发起外呼，或等待来电弹屏后接听"), 12.5, 400, "#8B99AD",
                     empty);
    es->setAlignment(Qt::AlignCenter);
    el->addWidget(es);
    auto* eb = btn(QCoreApplication::translate("calldesk", "前往拨号工作台"), "primary", empty);
    eb->setFocusPolicy(Qt::NoFocus);
    connect(eb, &QPushButton::clicked, this, [this]() {
        if (host_) host_->navigate("dialer");
    });
    el->addWidget(eb, 0, Qt::AlignHCenter);
    stack_->addWidget(empty);

    // ---------------- 通话页 ----------------
    auto* page = new QWidget(stack_);
    auto* pl = new QHBoxLayout(page);
    pl->setContentsMargins(22, 20, 22, 20);
    pl->setSpacing(18);

    // 左卡片
    auto* lc = card(page);
    pl->addWidget(lc, 1);
    auto* lv = new QVBoxLayout(lc);
    lv->setContentsMargins(24, 20, 24, 20);
    lv->setSpacing(10);

    auto* top = new QHBoxLayout();
    top->setSpacing(8);
    ai_chip_ = chip(QCoreApplication::translate("calldesk", "AI 接管中"), "purple", lc);
    rec_chip_ = chip(QCoreApplication::translate("calldesk", "● 录音中"), "red", lc);
    top->addWidget(ai_chip_);
    top->addWidget(rec_chip_);
    top->addStretch(1);
    lv->addLayout(top);

    avatar_ = new Avatar(QCoreApplication::translate("calldesk", "客"), 64, lc);
    lv->addWidget(avatar_, 0, Qt::AlignHCenter);
    name_ = label(QString(), 20, 700, "#16233A", lc);
    name_->setAlignment(Qt::AlignCenter);
    lv->addWidget(name_);
    number_ = label(QString(), 15, 500, "#5A6B83", lc);
    number_->setAlignment(Qt::AlignCenter);
    lv->addWidget(number_);
    auto* tags = new QHBoxLayout();
    tags->setSpacing(6);
    tags->addStretch(1);
    tag_dir_ = chip(QCoreApplication::translate("calldesk", "呼入"), "outline", lc);
    tag_prior_ = chip(QCoreApplication::translate("calldesk", "第 1 次来电"), "outline", lc);
    tags->addWidget(tag_dir_);
    tags->addWidget(tag_prior_);
    tags->addStretch(1);
    lv->addLayout(tags);
    lv->addSpacing(4);

    timer_ = label(QStringLiteral("00:00"), 42, 600, "#16233A", lc);
    timer_->setAlignment(Qt::AlignCenter);
    timer_->setStyleSheet(timer_->styleSheet() + "font-family:'SF Mono', Menlo, Consolas, monospace;");
    lv->addWidget(timer_);
    status_ = label(QCoreApplication::translate("calldesk", "● 通话中"), 12.5, 500, "#0B7F3D", lc);
    status_->setAlignment(Qt::AlignCenter);
    lv->addWidget(status_);

    // 声波条
    bars_ = new QWidget(lc);
    bars_->setFixedHeight(34);
    auto* bl = new QHBoxLayout(bars_);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->setSpacing(4);
    bl->addStretch(1);
    for (int i = 0; i < 18; ++i) {
        auto* b = new QFrame(bars_);
        b->setProperty("bar", true);
        b->setProperty("paused", false);
        b->setFixedWidth(3);
        b->setFixedHeight(6);
        bl->addWidget(b, 0, Qt::AlignVCenter);
    }
    bl->addStretch(1);
    lv->addWidget(bars_);
    lv->addSpacing(2);

    // 控制按钮
    auto mk_ctrl = [&](const QString& text, const char* extra_prop) {
        auto* b = btn(text, "cbtn", lc);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setMinimumHeight(58);
        b->setFocusPolicy(Qt::NoFocus);
        b->setProperty("on", false);
        if (extra_prop) b->setProperty(extra_prop, true);
        return b;
    };
    auto* controls = new QHBoxLayout();
    controls->setSpacing(8);
    btn_mute_ = mk_ctrl(QCoreApplication::translate("calldesk", "静音"), nullptr);
    btn_hold_ = mk_ctrl(QCoreApplication::translate("calldesk", "保持"), nullptr);
    auto* btn_transfer = mk_ctrl(QCoreApplication::translate("calldesk", "转接"), nullptr);
    btn_record_ = mk_ctrl(QCoreApplication::translate("calldesk", "录音中"), "rec");
    btn_ai_ = mk_ctrl(QCoreApplication::translate("calldesk", "AI 接管"), "ai");
    auto* btn_hang = mk_ctrl(QCoreApplication::translate("calldesk", "挂断"), nullptr);
    btn_hang->setProperty("hang", true);
    controls->addWidget(btn_mute_);
    controls->addWidget(btn_hold_);
    controls->addWidget(btn_transfer);
    controls->addWidget(btn_record_);
    controls->addWidget(btn_ai_);
    controls->addWidget(btn_hang);
    lv->addLayout(controls);
    lv->addSpacing(2);

    // 底部元信息
    auto* meta = new QHBoxLayout();
    meta->setSpacing(12);
    auto add_meta = [&](const QString& cap, QLabel*& out) {
        auto* col = new QVBoxLayout();
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(1);
        col->addWidget(label(cap, 10.5, 400, "#8B99AD", lc));
        out = label(QStringLiteral("—"), 12, 500, "#33455F", lc);
        col->addWidget(out);
        meta->addLayout(col, 1);
    };
    add_meta(QCoreApplication::translate("calldesk", "通话线路"), meta_account_);
    add_meta(QCoreApplication::translate("calldesk", "语音编码"), meta_codec_);
    add_meta(QCoreApplication::translate("calldesk", "通话 ID"), meta_callid_);
    meta_callid_->setStyleSheet(meta_callid_->styleSheet() +
                                "font-family:'SF Mono', Menlo, Consolas, monospace;");
    lv->addLayout(meta);

    // 右卡片：AI 面板
    auto* rc = card(page);
    pl->addWidget(rc, 1);
    auto* rv = new QVBoxLayout(rc);
    rv->setContentsMargins(20, 16, 20, 16);
    rv->setSpacing(10);
    auto* rh = new QHBoxLayout();
    rh->setSpacing(6);
    auto* pdot = label(QStringLiteral("●"), 13, 700, "#6D4AFF", rc);
    rh->addWidget(pdot);
    panel_title_ = label(QCoreApplication::translate("calldesk", "AI 服务 · 未连接"), 14.5, 600, "#16233A", rc);
    rh->addWidget(panel_title_);
    rh->addStretch(1);
    panel_chip_ = chip(QCoreApplication::translate("calldesk", "AI 未连接"), "gray", rc);
    latency_chip_ = chip(QCoreApplication::translate("calldesk", "延迟 —"), "green", rc);
    rh->addWidget(panel_chip_);
    rh->addWidget(latency_chip_);
    rv->addLayout(rh);

    flow_box_ = new QWidget(rc);
    flow_box_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* fg = new QGridLayout(flow_box_);
    fg->setContentsMargins(0, 0, 0, 0);
    fg->setSpacing(0);

    offline_box_ = new QWidget(flow_box_);
    auto* ol = new QVBoxLayout(offline_box_);
    ol->setAlignment(Qt::AlignCenter);
    ol->setSpacing(8);
    auto* oo = new QLabel(QStringLiteral("◌"), offline_box_);
    oo->setAlignment(Qt::AlignCenter);
    oo->setStyleSheet("font-size:40px; color:#B4C0D2; background:transparent;");
    ol->addWidget(oo);
    auto* ot = label(QCoreApplication::translate("calldesk", "AI 未连接"), 15, 600, "#5A6B83", offline_box_);
    ot->setAlignment(Qt::AlignCenter);
    ol->addWidget(ot);
    auto* od = label(QCoreApplication::translate("calldesk", "人工外呼默认不建立 AI WebSocket 连接；如需 AI 接待或实时转写，点击左侧「AI 接管」按需建立。"),
                     12, 400, "#8B99AD", offline_box_);
    od->setWordWrap(true);
    od->setAlignment(Qt::AlignCenter);
    od->setMaximumWidth(290);
    ol->addWidget(od, 0, Qt::AlignHCenter);
    fg->addWidget(offline_box_, 0, 0);

    flow_scroll_ = new QScrollArea(flow_box_);
    flow_scroll_->setWidgetResizable(true);
    flow_scroll_->setFrameShape(QFrame::NoFrame);
    flow_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* flow_content = new QWidget(flow_scroll_);
    auto* fcl = new QVBoxLayout(flow_content);
    fcl->setContentsMargins(2, 4, 8, 4);
    fcl->setSpacing(8);
    flow_scroll_->setWidget(flow_content);
    fg->addWidget(flow_scroll_, 0, 0);
    rv->addWidget(flow_box_, 1);

    auto* insight = new QHBoxLayout();
    insight->setSpacing(6);
    insight->addWidget(label(QCoreApplication::translate("calldesk", "实时洞察"), 11, 600, "#8B99AD", rc));
    insight_chip_ = chip(QCoreApplication::translate("calldesk", "暂无洞察"), "gray", rc);
    insight->addWidget(insight_chip_);
    insight->addStretch(1);
    rv->addLayout(insight);

    auto* barge = new QHBoxLayout();
    barge->setSpacing(8);
    tts_status_ = label(QCoreApplication::translate("calldesk", "AI 未连接 · 人工通话中"), 12, 500, "#5A6B83", rc);
    barge->addWidget(tts_status_, 1);
    btn_barge_ = btn(QCoreApplication::translate("calldesk", "打断播报"), "ghost", rc);
    btn_barge_->setFixedHeight(32);
    btn_barge_->setFocusPolicy(Qt::NoFocus);
    barge->addWidget(btn_barge_);
    rv->addLayout(barge);

    stack_->addWidget(page);
    stack_->setCurrentIndex(0);

    connect(btn_mute_, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->toggle_mute();
    });
    connect(btn_hold_, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->toggle_hold();
    });
    connect(btn_transfer, &QPushButton::clicked, this, [this]() {
        if (host_) host_->show_transfer_layer();
    });
    connect(btn_record_, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->toggle_record();
    });
    connect(btn_ai_, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->toggle_ai_takeover();
    });
    connect(btn_hang, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->hangup();
    });
    connect(btn_barge_, &QPushButton::clicked, this, [this]() {
        if (ctrl_) ctrl_->barge_in();
    });

    // 声波条独立 40 ms 刷新（≈25 fps）：只读 AudioBridge 电平，不依赖整页 refresh
    auto* bar_timer = new QTimer(this);
    bar_timer->setInterval(40);
    connect(bar_timer, &QTimer::timeout, this, [this]() {
        if (isVisible() && stack_ && stack_->currentIndex() == 1) tick_voice_bars();
    });
    bar_timer->start();
}

void CallView::tick_voice_bars() {
    if (!bars_ || !ctrl_) return;
    const CallSnapshot snap = ctrl_->calls().snapshot();
    const bool active = snap.active && snap.state == sip::CallState::Connected && !snap.held;
    double target = 0.0;
    if (active) {
        // 输入（本地麦）与输出（远端客户 / AI 播报）取较大者；人声 RMS 约 0.02–0.25，放大映射到条高
        const media::AudioLevels lv = ctrl_->audio_levels();
        target = std::max({static_cast<double>(lv.microphone), static_cast<double>(lv.remote),
                           static_cast<double>(lv.ai)});
        target = std::min(1.0, target * 2.2);
    }
    // 快攻慢放包络：有声音立即抬起，安静时自然回落；非通话态归零（静止低位）
    if (!active) {
        bar_display_ = 0.0;
    } else if (target > bar_display_) {
        bar_display_ = target;
    } else {
        bar_display_ = bar_display_ * 0.82 + target * 0.18;
    }
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const auto bars = bars_->findChildren<QFrame*>();
    int i = 0;
    for (QFrame* b : bars) {
        if (!b->property("bar").toBool()) continue;
        if (b->property("paused").toBool() == active) set_prop(b, "paused", !active);
        int hgt = 5;
        if (active && bar_display_ > 0.001) {
            // 每根条固定权重 + 轻微时间相位；条高整体随真实电平起伏，静音时回到低位
            const double weight = 0.45 + 0.55 * std::abs(std::sin(i * 0.9 + 0.6));
            const double ripple = 0.85 + 0.15 * std::sin(static_cast<double>(now) / 90.0 + i * 0.7);
            hgt = 5 + static_cast<int>(16.0 * std::min(1.0, bar_display_ * weight * ripple));
        }
        if (b->height() != hgt) b->setFixedHeight(hgt);
        ++i;
    }
}

void CallView::update_timer_and_status(const CallSnapshot& snap) {
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (snap.held && !was_held_) {
        was_held_ = true;
        hold_started_ms_ = now;
    } else if (!snap.held && was_held_) {
        was_held_ = false;
        if (hold_started_ms_ > 0) held_accum_ms_ += qMax<int64_t>(0, now - hold_started_ms_);
        hold_started_ms_ = 0;
    }
    int64_t elapsed = 0;
    if (snap.connected_at_ms > 0) {
        elapsed = now - snap.connected_at_ms - held_accum_ms_ -
                  (snap.held && hold_started_ms_ > 0 ? (now - hold_started_ms_) : 0);
        if (elapsed < 0) elapsed = 0;
    }
    timer_->setText(dur_ms(elapsed));

    QString st;
    const char* col = "#0B7F3D";
    switch (snap.state) {
        case sip::CallState::Incoming:
            st = QCoreApplication::translate("calldesk", "来电振铃中…");
            col = "#B25E00";
            break;
        case sip::CallState::Dialing:
            st = QCoreApplication::translate("calldesk", "正在呼叫…");
            col = "#2563EB";
            break;
        case sip::CallState::Ringing:
            st = QCoreApplication::translate("calldesk", "对方振铃中…");
            col = "#2563EB";
            break;
        case sip::CallState::Held:
            st = QCoreApplication::translate("calldesk", "已保持 · 客户正在等待");
            col = "#B25E00";
            break;
        case sip::CallState::Transferring:
            st = QCoreApplication::translate("calldesk", "转接中 · 正在呼叫 %1…")
                     .arg(snap.transfer_target.empty() ? QCoreApplication::translate("calldesk", "对方") : qs(snap.transfer_target));
            col = "#B25E00";
            break;
        case sip::CallState::Connected:
            st = snap.ai_active ? QCoreApplication::translate("calldesk", "通话中 · 已接通，AI 正在接待")
                                : QCoreApplication::translate("calldesk", "通话中 · 已接通，人工接待中");
            break;
        case sip::CallState::Ended:
            st = QCoreApplication::translate("calldesk", "通话已结束");
            col = "#8B99AD";
            break;
        default:
            st = QCoreApplication::translate("calldesk", "通话中");
            break;
    }
    status_->setText(QStringLiteral("● ") + st);
    status_->setStyleSheet(QString("font-size:12.5px; font-weight:500; color:%1; background:transparent;").arg(col));
}

void CallView::rebuild_flow(const CallSnapshot& snap) {
    const bool online = snap.ws_connected;

    // 面板头部与播报状态（每次都同步）
    if (!online) {
        panel_title_->setText(QCoreApplication::translate("calldesk", "AI 服务 · 未连接"));
        set_chip(panel_chip_, QCoreApplication::translate("calldesk", "AI 未连接"), "gray");
        set_visible(latency_chip_, false);
        tts_status_->setText(QCoreApplication::translate("calldesk", "AI 未连接 · 人工通话中"));
        btn_barge_->setEnabled(false);
    } else {
        panel_title_->setText(QCoreApplication::translate("calldesk", "AI 实时转写"));
        set_chip(panel_chip_, snap.ai_active ? QCoreApplication::translate("calldesk", "AI 接管中") : QCoreApplication::translate("calldesk", "人工接管中"),
                 snap.ai_active ? "purple" : "blue");
        const int lat = ctrl_->last_ai_latency_ms();
        if (lat > 0) {
            set_visible(latency_chip_, true);
            set_chip(latency_chip_, QCoreApplication::translate("calldesk", "延迟 %1ms").arg(lat),
                     lat > 3000 ? "red" : (lat > 1200 ? "amber" : "green"));
        } else {
            set_visible(latency_chip_, false);
        }
        tts_status_->setText(snap.ai_active ? QCoreApplication::translate("calldesk", "AI 正在播报回复…")
                                            : QCoreApplication::translate("calldesk", "人工通话中 · 实时转写中"));
        btn_barge_->setEnabled(snap.ai_active && snap.ws_connected);
    }

    const auto& segs = ctrl_->current_segments();
    QString sig = QStringLiteral("%1|%2").arg(online ? 1 : 0).arg(segs.size());
    for (const auto& s : segs) {
        sig += QStringLiteral("|%1:%2:%3:%4").arg(qs(s.speaker)).arg(s.t).arg(qs(s.text).size()).arg(qHash(qs(s.text)));
    }
    if (sig == last_flow_signature_) return;
    last_flow_signature_ = sig;

    set_visible(offline_box_, !online);
    set_visible(flow_scroll_, online);
    if (!online) return;

    QWidget* content = flow_scroll_->widget();
    auto* lay = qobject_cast<QVBoxLayout*>(content->layout());
    if (!lay) return;
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    int count = 0;
    for (const auto& s : segs) {
        const bool ai = s.speaker == "ai";
        const bool agent = s.speaker == "agent";
        const QString who = ai ? QCoreApplication::translate("calldesk", "AI 助理")
                               : (agent ? QCoreApplication::translate("calldesk", "人工坐席") : QCoreApplication::translate("calldesk", "客户"));
        const QString when = ts_mmss(s.t);
        auto* wrap = new QWidget(content);
        auto* wh = new QHBoxLayout(wrap);
        wh->setContentsMargins(0, 0, 0, 0);
        wh->setSpacing(0);
        auto* msg = new QFrame(wrap);
        msg->setProperty("msg", ai ? "ai" : (agent ? "agent" : "cust"));
        auto* mv = new QVBoxLayout(msg);
        mv->setContentsMargins(10, 7, 10, 9);
        mv->setSpacing(3);
        auto* mh = new QLabel(msg);
        mh->setText((ai || agent) ? QStringLiteral("%1  ·  %2").arg(who, when)
                                  : QStringLiteral("%1  ·  %2").arg(when, who));
        mh->setStyleSheet("font-size:10.5px; color:#8B99AD; background:transparent;");
        auto* mb = new QLabel(qs(s.text), msg);
        mb->setWordWrap(true);
        mb->setTextFormat(Qt::PlainText);
        mb->setMaximumWidth(286);
        mb->setStyleSheet("font-size:12.5px; color:#16233A; background:transparent;");
        mv->addWidget(mh);
        mv->addWidget(mb);
        if (ai || agent) {
            wh->addWidget(msg);
            wh->addStretch(1);
        } else {
            wh->addStretch(1);
            wh->addWidget(msg);
        }
        lay->addWidget(wrap);
        ++count;
    }
    if (count == 0) {
        auto* hint = label(QCoreApplication::translate("calldesk", "已连接 AI 服务，等待实时转写…"), 12, 400, "#8B99AD", content);
        hint->setAlignment(Qt::AlignCenter);
        lay->addWidget(hint);
    }
    lay->addStretch(1);
    QTimer::singleShot(0, this, [this]() {
        if (flow_scroll_ && flow_scroll_->verticalScrollBar())
            flow_scroll_->verticalScrollBar()->setValue(flow_scroll_->verticalScrollBar()->maximum());
    });
}

void CallView::refresh() {
    if (!ctrl_) return;
    const CallSnapshot snap = ctrl_->calls().snapshot();
    if (!snap.active) {
        stack_->setCurrentIndex(0);
        tracked_call_id_.clear();
        shown_segments_ = -1;
        shown_online_ = false;
        last_flow_signature_.clear();
        was_held_ = false;
        held_accum_ms_ = 0;
        hold_started_ms_ = 0;
        return;
    }
    stack_->setCurrentIndex(1);
    if (tracked_call_id_ != qs(snap.call_id)) {
        tracked_call_id_ = qs(snap.call_id);
        held_accum_ms_ = 0;
        hold_started_ms_ = 0;
        was_held_ = false;
        last_flow_signature_.clear();
    }

    // 徽标
    set_chip(ai_chip_, snap.ai_active ? QCoreApplication::translate("calldesk", "AI 接管中") : QCoreApplication::translate("calldesk", "人工接管中"),
             snap.ai_active ? "purple" : "blue");
    set_visible(rec_chip_, snap.recording);

    // 人员
    QString acc_name = qs(snap.account_name);
    if (acc_name.isEmpty()) {
        sip::Account acc;
        if (ctrl_->accounts().get(snap.account_id, acc)) acc_name = qs(acc.name);
    }
    name_->setText(snap.contact_name.empty() ? qs(format_dial_display(snap.number)) : qs(snap.contact_name));
    number_->setText(qs(format_dial_display(snap.number)));
    avatar_->set_text(initials_of(snap.contact_name, snap.number));
    const auto colors = avatar_colors(snap.contact_name.empty() ? snap.number : snap.contact_name);
    avatar_->set_colors(colors.first, colors.second);
    tag_dir_->setText((snap.direction == "in" ? QCoreApplication::translate("calldesk", "呼入 · ") : QCoreApplication::translate("calldesk", "呼出 · ")) +
                      (acc_name.isEmpty() ? QCoreApplication::translate("calldesk", "未知线路") : acc_name));
    if (snap.direction == "in" && snap.prior_call_count > 0) {
        tag_prior_->setText(QCoreApplication::translate("calldesk", "第 %1 次来电").arg(snap.prior_call_count + 1));
        tag_prior_->show();
    } else {
        tag_prior_->hide();
    }

    update_timer_and_status(snap);

    // 声波条由真实输入/输出电平驱动（麦克风 / 远端客户 / AI 播报）；无音频输入时降为静态
    tick_voice_bars();

    // 控制按钮
    set_prop(btn_mute_, "on", snap.muted);
    set_prop(btn_hold_, "on", snap.held);
    btn_hold_->setText(snap.held ? QCoreApplication::translate("calldesk", "恢复") : QCoreApplication::translate("calldesk", "保持"));
    set_prop(btn_record_, "on", snap.recording);
    btn_record_->setText(snap.recording ? QCoreApplication::translate("calldesk", "录音中") : QCoreApplication::translate("calldesk", "已停止"));
    set_prop(btn_ai_, "on", snap.ai_active);
    btn_ai_->setText(snap.ai_active ? QCoreApplication::translate("calldesk", "转人工接管") : QCoreApplication::translate("calldesk", "AI 接管"));

    // 元信息
    meta_account_->setText(acc_name.isEmpty() ? QStringLiteral("—") : acc_name);
    const CallRecord& rec = ctrl_->calls().current_record();
    QString codec = QStringLiteral("PCMA · 8kHz");
    if (!rec.codec.empty()) codec = qs(rec.codec) + QStringLiteral(" · 8kHz");
    meta_codec_->setText(codec);
    meta_callid_->setText(qs(snap.call_id));

    // 实时洞察（基于实时转写本地生成）
    if (insight_chip_) {
        const std::string it = ctrl_->current_insight_text();
        set_chip(insight_chip_, it.empty() ? QCoreApplication::translate("calldesk", "暂无洞察") : qs(it),
                 it.empty() ? "gray" : "green");
    }

    rebuild_flow(snap);
}

}  // namespace calldesk::ui
