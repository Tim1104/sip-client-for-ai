// SPDX-License-Identifier: GPL-3.0-or-later
// 转接弹窗：盲转 / 咨询转、在线分机快速填入、AI 默认转人工目标提示、咨询态与完成/取消
#include <QCoreApplication>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

TransferLayer::TransferLayer(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addStretch(1);
    auto* row = new QHBoxLayout();
    row->addStretch(1);
    auto* cardw = new QWidget(this);
    cardw->setObjectName("modalCard");
    cardw->setAttribute(Qt::WA_StyledBackground, true);
    cardw->setFixedWidth(480);
    row->addWidget(cardw);
    row->addStretch(1);
    root->addLayout(row);
    root->addStretch(1);

    auto* cv = new QVBoxLayout(cardw);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(0);

    // 头部
    auto* head = new QWidget(cardw);
    auto* hh = new QHBoxLayout(head);
    hh->setContentsMargins(20, 16, 14, 8);
    hh->addWidget(label(QCoreApplication::translate("calldesk", "转接通话"), 16, 700, "#16233A", head));
    hh->addStretch(1);
    auto* close_btn = icon_btn(QStringLiteral("✕"), QCoreApplication::translate("calldesk", "关闭"), head);
    close_btn->setFocusPolicy(Qt::NoFocus);
    hh->addWidget(close_btn);
    cv->addWidget(head);

    // 主体
    auto* body = new QWidget(cardw);
    auto* bv = new QVBoxLayout(body);
    bv->setContentsMargins(20, 4, 20, 12);
    bv->setSpacing(10);

    auto* segw = new QFrame(body);
    segw->setProperty("segwrap", true);
    auto* sh = new QHBoxLayout(segw);
    sh->setContentsMargins(3, 3, 3, 3);
    sh->setSpacing(3);
    seg_blind_ = btn(QCoreApplication::translate("calldesk", "盲转"), "seg", segw);
    seg_consult_ = btn(QCoreApplication::translate("calldesk", "咨询转"), "seg", segw);
    seg_blind_->setCheckable(true);
    seg_consult_->setCheckable(true);
    seg_blind_->setAutoExclusive(true);
    seg_consult_->setAutoExclusive(true);
    seg_blind_->setFocusPolicy(Qt::NoFocus);
    seg_consult_->setFocusPolicy(Qt::NoFocus);
    seg_blind_->setFixedHeight(28);
    seg_consult_->setFixedHeight(28);
    sh->addWidget(seg_blind_);
    sh->addWidget(seg_consult_);
    bv->addWidget(segw, 0, Qt::AlignLeft);

    bv->addWidget(label(QCoreApplication::translate("calldesk", "转接对象（分机号或手机号）"), 11.5, 500, "#5A6B83", body));
    input_ = new QLineEdit(body);
    input_->setPlaceholderText(QCoreApplication::translate("calldesk", "输入分机号 / 手机号"));
    bv->addWidget(input_);

    bv->addWidget(label(QCoreApplication::translate("calldesk", "在线分机 · 点击快速填入"), 11, 400, "#8B99AD", body));
    agents_box_ = new QWidget(body);
    auto* al = new QVBoxLayout(agents_box_);
    al->setContentsMargins(0, 0, 0, 0);
    al->setSpacing(6);
    bv->addWidget(agents_box_);

    hint_ = label(QString(), 11.5, 400, "#7B8BA3", body);
    hint_->setWordWrap(true);
    bv->addWidget(hint_);

    consult_box_ = new QFrame(body);
    consult_box_->setProperty("soft", true);
    auto* cbv = new QVBoxLayout(consult_box_);
    cbv->setContentsMargins(12, 10, 12, 10);
    cbv->setSpacing(8);
    consult_status_ = label(QString(), 12, 500, "#33455F", consult_box_);
    consult_status_->setWordWrap(true);
    cbv->addWidget(consult_status_);
    auto* cbh = new QHBoxLayout();
    cbh->setSpacing(8);
    consult_complete_ = btn(QCoreApplication::translate("calldesk", "完成转接"), "primary", consult_box_);
    consult_cancel_ = btn(QCoreApplication::translate("calldesk", "取消咨询"), "ghost", consult_box_);
    consult_complete_->setFixedHeight(32);
    consult_cancel_->setFixedHeight(32);
    consult_complete_->setFocusPolicy(Qt::NoFocus);
    consult_cancel_->setFocusPolicy(Qt::NoFocus);
    cbh->addWidget(consult_complete_);
    cbh->addWidget(consult_cancel_);
    cbh->addStretch(1);
    cbv->addLayout(cbh);
    consult_box_->hide();
    bv->addWidget(consult_box_);

    error_ = label(QString(), 11.5, 500, "#E03131", body);
    error_->setWordWrap(true);
    error_->hide();
    bv->addWidget(error_);
    cv->addWidget(body);

    // 底部
    auto* foot = new QWidget(cardw);
    auto* fh = new QHBoxLayout(foot);
    fh->setContentsMargins(20, 4, 20, 18);
    fh->setSpacing(8);
    fh->addStretch(1);
    auto* cancel = btn(QCoreApplication::translate("calldesk", "取消"), "ghost", foot);
    confirm_btn_ = btn(QCoreApplication::translate("calldesk", "确认转接"), "primary", foot);
    cancel->setFixedHeight(36);
    confirm_btn_->setFixedHeight(36);
    cancel->setFocusPolicy(Qt::NoFocus);
    confirm_btn_->setFocusPolicy(Qt::NoFocus);
    fh->addWidget(cancel);
    fh->addWidget(confirm_btn_);
    cv->addWidget(foot);
    cv->addStretch(1);

    connect(seg_blind_, &QPushButton::clicked, this, [this]() { set_blind(true); });
    connect(seg_consult_, &QPushButton::clicked, this, [this]() { set_blind(false); });
    connect(cancel, &QPushButton::clicked, this, [this]() { hide(); });
    connect(close_btn, &QPushButton::clicked, this, [this]() { hide(); });
    connect(confirm_btn_, &QPushButton::clicked, this, [this]() { confirm(); });
    connect(input_, &QLineEdit::returnPressed, this, [this]() { confirm(); });
    connect(consult_complete_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        std::string err;
        if (ctrl_->complete_attended_transfer(&err)) {
            consult_open_ = false;
            hide();
        } else {
            error_->setText(qs(err.empty() ? QCoreApplication::translate("calldesk", "完成转接失败").toStdString() : err));
            error_->show();
        }
    });
    connect(consult_cancel_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        ctrl_->cancel_attended_transfer();
        consult_open_ = false;
        consult_box_->hide();
        confirm_btn_->show();
        confirm_btn_->setText(QCoreApplication::translate("calldesk", "呼叫并咨询"));
        error_->hide();
    });
    hide();
}

void TransferLayer::set_blind(bool blind) {
    if (!blind && consult_open_) {
        // 咨询进行中不能直接切到咨询转（已处于咨询转）
        seg_blind_->setChecked(false);
        seg_consult_->setChecked(true);
        return;
    }
    if (blind && consult_open_ && ctrl_) {
        ctrl_->cancel_attended_transfer();
        consult_open_ = false;
    }
    blind_ = blind;
    seg_blind_->setChecked(blind);
    seg_consult_->setChecked(!blind);
    error_->hide();
    if (blind) {
        consult_box_->hide();
        confirm_btn_->show();
        confirm_btn_->setText(QCoreApplication::translate("calldesk", "确认转接"));
    } else {
        consult_box_->setVisible(consult_open_);
        confirm_btn_->setVisible(!consult_open_);
        confirm_btn_->setText(QCoreApplication::translate("calldesk", "呼叫并咨询"));
    }
}

void TransferLayer::rebuild_agents() {
    if (!ctrl_) return;
    auto* lay = qobject_cast<QVBoxLayout*>(agents_box_->layout());
    if (!lay) return;
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    const std::string default_target = ctrl_->settings().get_string("ai.handover_target", "8005");
    QString default_name;
    auto add_row = [&](const std::string& ext, const std::string& name, const QString& sub, const QString& chip_text,
                       const char* chip_kind, bool is_default) {
        auto* row = new QPushButton(agents_box_);
        row->setObjectName("agentRow");
        row->setFixedHeight(54);
        row->setCursor(Qt::PointingHandCursor);
        row->setFocusPolicy(Qt::NoFocus);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(10, 6, 10, 6);
        rl->setSpacing(8);
        auto* av = new Avatar(initials_of(name, ext), 28, row);
        const auto colors = avatar_colors(name.empty() ? ext : name);
        av->set_colors(colors.first, colors.second);
        av->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        rl->addWidget(av);
        auto* tv = new QVBoxLayout();
        tv->setContentsMargins(0, 0, 0, 0);
        tv->setSpacing(1);
        auto* nl = new QLabel(qs(ext) + QStringLiteral(" · ") + qs(name), row);
        nl->setStyleSheet("font-size:12.5px; font-weight:600; color:#16233A; background:transparent;");
        nl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto* sl = new QLabel(sub, row);
        sl->setStyleSheet("font-size:11px; color:#7B8BA3; background:transparent;");
        sl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tv->addWidget(nl);
        tv->addWidget(sl);
        rl->addLayout(tv, 1);
        if (is_default) {
            auto* flag = chip(QCoreApplication::translate("calldesk", "AI 默认"), "purple", row);
            flag->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            rl->addWidget(flag);
        }
        auto* st = chip(chip_text, chip_kind, row);
        st->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        rl->addWidget(st);
        const QString fill = qs(ext);
        connect(row, &QPushButton::clicked, this, [this, fill]() {
            input_->setText(fill);
            input_->setFocus();
            input_->setCursorPosition(input_->text().size());
        });
        lay->addWidget(row);
    };

    const auto targets = ctrl_->contacts().handover_targets();
    std::vector<std::string> shown;
    for (const auto& t : targets) {
        const bool is_default = t.ext == default_target;
        if (is_default) default_name = qs(t.name);
        add_row(t.ext, t.name, t.builtin_queue ? QCoreApplication::translate("calldesk", "技能组队列 · 空闲 · 可接转接")
                                               : QCoreApplication::translate("calldesk", "空闲 · 可接转接"),
                QCoreApplication::translate("calldesk", "空闲"), "green", is_default);
        shown.push_back(t.ext);
    }
    // 其余同事分机（未开通 AI 转人工的也列出，便于人工转接）
    ContactQuery q;
    q.tab = "colleague";
    q.limit = 50;
    for (const auto& c : ctrl_->contacts().list(q)) {
        if (c.ext.empty()) continue;
        bool already = false;
        for (const auto& e : shown)
            if (e == c.ext) already = true;
        if (already) continue;
        shown.push_back(c.ext);
        add_row(c.ext, c.name, c.ai_handover ? QCoreApplication::translate("calldesk", "空闲 · 可接转接") : QCoreApplication::translate("calldesk", "空闲 · 未开通 AI 转人工"),
                QCoreApplication::translate("calldesk", "空闲"), "green", false);
    }
    if (default_name.isEmpty()) default_name = QCoreApplication::translate("calldesk", "客服二组");
    hint_->setText(QCoreApplication::translate("calldesk", "AI 转人工默认目标：%1 · %2（可在「AI 接入 → 自动策略」修改）")
                       .arg(qs(default_target), default_name));
}

void TransferLayer::open() {
    error_->hide();
    consult_open_ = false;
    consult_box_->hide();
    set_blind(true);
    QString def = ctrl_ ? qs(ctrl_->settings().get_string("ai.handover_target", "8005")) : QStringLiteral("8005");
    if (def.isEmpty()) def = QStringLiteral("8005");
    input_->setText(def);
    rebuild_agents();
    show();
    raise();
    input_->setFocus();
    input_->selectAll();
}

void TransferLayer::confirm() {
    if (!ctrl_) return;
    error_->hide();
    const std::string target = sanitize_dial_input(ss(input_->text().trimmed()));
    if (target.empty()) {
        error_->setText(QCoreApplication::translate("calldesk", "请输入转接对象的分机号或手机号"));
        error_->show();
        return;
    }
    if (!is_valid_dial_number(target)) {
        error_->setText(QCoreApplication::translate("calldesk", "转接号码格式不正确"));
        error_->show();
        return;
    }
    const CallSnapshot snap = ctrl_->calls().snapshot();
    if (!snap.active) {
        error_->setText(QCoreApplication::translate("calldesk", "当前没有进行中的通话"));
        error_->show();
        return;
    }
    sip::Account self_acc;
    if (ctrl_->accounts().get(snap.account_id, self_acc) && !self_acc.username.empty() &&
        target == self_acc.username) {
        error_->setText(QCoreApplication::translate("calldesk", "不能转接给自己的分机"));
        error_->show();
        return;
    }
    std::string err;
    if (blind_) {
        if (ctrl_->blind_transfer(target, &err)) {
            hide();
        } else {
            error_->setText(qs(err.empty() ? QCoreApplication::translate("calldesk", "转接失败，通话已恢复").toStdString() : err));
            error_->show();
        }
    } else {
        if (consult_open_) return;
        if (ctrl_->start_attended_transfer(target, &err)) {
            consult_open_ = true;
            consult_box_->show();
            consult_status_->setText(QCoreApplication::translate("calldesk", "正在呼叫 %1…").arg(qs(target)));
            consult_complete_->setEnabled(false);
            confirm_btn_->hide();
            if (layout()) layout()->activate();
        } else {
            error_->setText(qs(err.empty() ? QCoreApplication::translate("calldesk", "咨询呼叫失败").toStdString() : err));
            error_->show();
        }
    }
}

void TransferLayer::refresh() {
    if (!isVisible() || !ctrl_) return;
    const CallSnapshot snap = ctrl_->calls().snapshot();
    if (!snap.active) {
        consult_open_ = false;
        hide();
        return;
    }
    if (!consult_open_) return;
    const QString tgt = qs(snap.consult_target);
    if (snap.consult_state == sip::CallState::Idle) {
        // 咨询未接通 / 对方拒接 / 已挂断 → 回到输入状态
        consult_open_ = false;
        consult_box_->hide();
        confirm_btn_->show();
        confirm_btn_->setText(QCoreApplication::translate("calldesk", "呼叫并咨询"));
        return;
    }
    QString st;
    bool connected = false;
    switch (snap.consult_state) {
        case sip::CallState::Dialing:
        case sip::CallState::Ringing:
            st = QCoreApplication::translate("calldesk", "咨询呼叫中 · 正在呼叫 %1…").arg(tgt);
            break;
        case sip::CallState::Connected:
        case sip::CallState::Held:
            st = QCoreApplication::translate("calldesk", "咨询通话已接通 · 与 %1 通话中，可点击「完成转接」").arg(tgt);
            connected = true;
            break;
        default:
            st = QCoreApplication::translate("calldesk", "咨询状态更新中…");
            break;
    }
    consult_status_->setText(st);
    consult_complete_->setEnabled(connected);
}

}  // namespace calldesk::ui
