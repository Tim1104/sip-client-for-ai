// SPDX-License-Identifier: GPL-3.0-or-later
// 来电弹屏：置顶显示来电号码/联系人/历史，提供拒接、AI 接听、人工接听
#include <QCoreApplication>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

IncomingPopup::IncomingPopup(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    setObjectName("incPopup");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(430);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto* top = new QFrame(this);
    top->setObjectName("incTop");
    top->setAttribute(Qt::WA_StyledBackground, true);
    auto* th = new QHBoxLayout(top);
    th->setContentsMargins(16, 10, 16, 10);
    th->setSpacing(6);
    title_ = label(QCoreApplication::translate("calldesk", "来电"), 12, 600, "#B42318", top);
    ring_ = label(QCoreApplication::translate("calldesk", "振铃中…"), 12, 500, "#B42318", top);
    th->addWidget(title_);
    th->addStretch(1);
    th->addWidget(ring_);
    v->addWidget(top);

    auto* body = new QWidget(this);
    auto* bv = new QVBoxLayout(body);
    bv->setContentsMargins(16, 14, 16, 16);
    bv->setSpacing(10);

    auto* person = new QHBoxLayout();
    person->setSpacing(10);
    avatar_ = new Avatar(QCoreApplication::translate("calldesk", "客"), 44, body);
    person->addWidget(avatar_);
    auto* pv = new QVBoxLayout();
    pv->setContentsMargins(0, 0, 0, 0);
    pv->setSpacing(2);
    name_ = label(QString(), 15, 600, "#16233A", body);
    sub_ = label(QString(), 11.5, 400, "#7B8BA3", body);
    pv->addWidget(name_);
    pv->addWidget(sub_);
    person->addLayout(pv, 1);
    ai_can_ = chip(QCoreApplication::translate("calldesk", "AI 可接待"), "purple", body);
    person->addWidget(ai_can_, 0, Qt::AlignVCenter);
    bv->addLayout(person);

    info1_ = label(QString(), 11.5, 400, "#5A6B83", body);
    info1_->setWordWrap(true);
    info2_ = label(QString(), 11.5, 400, "#5A6B83", body);
    info2_->setWordWrap(true);
    bv->addWidget(info1_);
    bv->addWidget(info2_);

    auto* actions = new QHBoxLayout();
    actions->setSpacing(8);
    auto* reject = btn(QCoreApplication::translate("calldesk", "拒接"), "ghost", body);
    auto* ai_btn = btn(QCoreApplication::translate("calldesk", "AI 接听"), "ai", body);
    auto* human = btn(QCoreApplication::translate("calldesk", "人工接听"), "primary", body);
    reject->setFixedHeight(40);
    ai_btn->setFixedHeight(40);
    human->setFixedHeight(40);
    reject->setFocusPolicy(Qt::NoFocus);
    ai_btn->setFocusPolicy(Qt::NoFocus);
    human->setFocusPolicy(Qt::NoFocus);
    actions->addWidget(reject, 1);
    actions->addWidget(ai_btn, 1);
    actions->addWidget(human, 1);
    bv->addLayout(actions);
    v->addWidget(body);

    connect(reject, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        ctrl_->reject_incoming();
        refresh();
    });
    connect(ai_btn, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        if (ctrl_->answer_incoming(true) && host_) host_->navigate("call");
        refresh();
    });
    connect(human, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        if (ctrl_->answer_incoming(false) && host_) host_->navigate("call");
        refresh();
    });
    hide();
}

void IncomingPopup::refresh() {
    if (!ctrl_) {
        hide();
        return;
    }
    const CallSnapshot snap = ctrl_->calls().snapshot();
    if (!snap.active || snap.state != sip::CallState::Incoming ||
        !ctrl_->settings().get_bool("notify.incoming_popup", true)) {
        if (isVisible()) hide();
        current_call_id_.clear();
        return;
    }
    const QString cid = qs(snap.call_id);
    const bool is_new = current_call_id_ != cid;
    current_call_id_ = cid;

    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    int64_t ring_ms = snap.started_at_ms > 0 ? now - snap.started_at_ms : 0;
    if (ring_ms < 0) ring_ms = 0;
    const int secs = static_cast<int>(ring_ms / 1000);
    ring_->setText(QCoreApplication::translate("calldesk", "振铃中… %1:%2")
                       .arg(secs / 60, 2, 10, QLatin1Char('0'))
                       .arg(secs % 60, 2, 10, QLatin1Char('0')));

    if (is_new) {
        QString acc = qs(snap.account_name);
        if (acc.isEmpty()) {
            sip::Account a;
            if (ctrl_->accounts().get(snap.account_id, a)) acc = qs(a.name);
        }
        title_->setText(QCoreApplication::translate("calldesk", "来电 · ") + (acc.isEmpty() ? QCoreApplication::translate("calldesk", "未知线路") : acc));

        Contact c;
        bool has_c = !snap.contact_id.empty() && ctrl_->contacts().get(snap.contact_id, c);
        if (!has_c) has_c = ctrl_->contacts().find_by_number(snap.number, c);
        const QString num_disp = qs(format_dial_display(snap.number));
        name_->setText(has_c ? qs(c.name) : num_disp);
        avatar_->set_text(initials_of(has_c ? c.name : "", snap.number));
        const auto col = avatar_colors(has_c ? c.name : snap.number);
        avatar_->set_colors(col.first, col.second);
        sub_->setText(num_disp + QStringLiteral(" · ") +
                      (snap.prior_call_count > 0
                           ? QCoreApplication::translate("calldesk", "第 %1 次来电").arg(snap.prior_call_count + 1)
                           : QCoreApplication::translate("calldesk", "新来电")));

        const bool ai_ok =
            ctrl_->ai().config_valid(nullptr) && ctrl_->settings().get_bool("ai.auto_answer_incoming", true);
        if (ai_ok)
            set_chip(ai_can_, QCoreApplication::translate("calldesk", "AI 可接待"), "purple");
        else
            set_chip(ai_can_, QCoreApplication::translate("calldesk", "AI 不可用"), "gray");

        QString l1;
        QString l2;
        if (has_c) {
            if (!c.company.empty()) l1 = QCoreApplication::translate("calldesk", "公司：") + qs(c.company);
            if (!c.note.empty())
                l1 = (l1.isEmpty() ? QString() : l1 + QStringLiteral(" · ")) + QCoreApplication::translate("calldesk", "备注：") + qs(c.note);
        }
        CallRecordQuery q;
        q.filter = "all";
        q.search = snap.number;
        q.limit = 1;
        q.descending = true;
        const auto prev = ctrl_->records().list(q);
        if (!prev.empty()) {
            const CallRecord& r = prev.front();
            l2 = QCoreApplication::translate("calldesk", "上次通话 ") + fmt_record_time(r.started_at, now) + QStringLiteral(" · ") +
                 result_label(r.result) +
                 (r.duration_sec > 0 ? QStringLiteral(" · ") + dur_sec(r.duration_sec) : QString());
        }
        info1_->setText(l1);
        info1_->setVisible(!l1.isEmpty());
        info2_->setText(l2);
        info2_->setVisible(!l2.isEmpty());
        adjustSize();
    }
    if (!isVisible()) {
        show();
        adjustSize();
    }
    raise();
}

}  // namespace calldesk::ui
