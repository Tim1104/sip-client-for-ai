// SPDX-License-Identifier: GPL-3.0-or-later
// 拨号工作台：号码输入与格式化、线路选择与注册状态、拨号盘、呼叫、今日概览、最近通话
#include <QCoreApplication>
#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

DialerView::DialerView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 20);
    root->setSpacing(18);

    // ---------------- 左：拨号卡 ----------------
    auto* left = card(this);
    root->addWidget(left, 1);
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(24, 22, 24, 22);
    lv->setSpacing(14);

    lv->addWidget(label(QCoreApplication::translate("calldesk", "发起呼叫"), 19, 700));
    lv->addWidget(label(QCoreApplication::translate("calldesk", "输入号码或分机号，选择外呼线路拨打；接通后可由人工或 AI 接管"), 11.5,
                        400, "#7B8BA3"));

    auto* num_row = new QHBoxLayout();
    num_row->setSpacing(8);
    input_ = new QLineEdit(left);
    input_->setProperty("big", true);
    input_->setPlaceholderText(QCoreApplication::translate("calldesk", "输入号码、分机号，或从联系人选择"));
    input_->setMaxLength(40);
    input_->setAccessibleName(QCoreApplication::translate("calldesk", "被叫号码"));
    num_row->addWidget(input_, 1);
    auto* bs = new QPushButton(QStringLiteral("⌫"), left);
    bs->setProperty("kind", "ghost");
    bs->setFixedSize(52, 50);
    bs->setToolTip(QCoreApplication::translate("calldesk", "删除最后一位"));
    bs->setCursor(Qt::PointingHandCursor);
    bs->setFocusPolicy(Qt::NoFocus);
    num_row->addWidget(bs);
    lv->addLayout(num_row);

    auto* meta = new QHBoxLayout();
    meta->setSpacing(10);
    meta->addWidget(label(QCoreApplication::translate("calldesk", "外呼线路"), 12, 500, "#5A6B83"));
    account_ = new QComboBox(left);
    account_->setMinimumWidth(220);
    account_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    meta->addWidget(account_, 1);
    reg_chip_ = chip(QCoreApplication::translate("calldesk", "未注册"), "gray", left);
    meta->addWidget(reg_chip_);
    lv->addLayout(meta);
    lv->addSpacing(4);

    auto* pad = new QWidget(left);
    auto* grid = new QGridLayout(pad);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(10);
    struct Key {
        const char* digit;
        const char* sub;
    };
    static const Key kKeys[12] = {{"1", ""},    {"2", "ABC"}, {"3", "DEF"}, {"4", "GHI"},
                                  {"5", "JKL"},  {"6", "MNO"}, {"7", "PQRS"}, {"8", "TUV"},
                                  {"9", "WXYZ"}, {"*", ""},    {"0", "+"},   {"#", ""}};
    for (int i = 0; i < 12; ++i) {
        const QString digit = QString::fromUtf8(kKeys[i].digit);
        auto* key = btn(QString(), "key", pad);
        key->setFixedHeight(54);
        key->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        key->setFocusPolicy(Qt::NoFocus);
        auto* kv = new QVBoxLayout(key);
        kv->setContentsMargins(0, 4, 0, 4);
        kv->setSpacing(0);
        auto* dl = new QLabel(digit, key);
        dl->setAlignment(Qt::AlignCenter);
        dl->setStyleSheet("font-size:20px; font-weight:500; color:#16233A; background:transparent;");
        dl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto* sl = new QLabel(QString::fromUtf8(kKeys[i].sub).isEmpty() ? QStringLiteral(" ")
                                                                         : QString::fromUtf8(kKeys[i].sub),
                              key);
        sl->setAlignment(Qt::AlignCenter);
        sl->setStyleSheet("font-size:9px; font-weight:500; color:#8B99AD; background:transparent;");
        sl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        kv->addWidget(dl);
        kv->addWidget(sl);
        connect(key, &QPushButton::clicked, this, [this, digit]() { append_key(digit); });
        grid->addWidget(key, i / 3, i % 3);
    }
    lv->addWidget(pad);

    call_btn_ = btn(QCoreApplication::translate("calldesk", "呼叫"), "primary", left);
    call_btn_->setFixedHeight(46);
    lv->addWidget(call_btn_);
    lv->addStretch(1);

    // ---------------- 右：今日概览 + 最近通话 ----------------
    auto* side = new QWidget(this);
    side->setFixedWidth(336);
    auto* sv = new QVBoxLayout(side);
    sv->setContentsMargins(0, 0, 0, 0);
    sv->setSpacing(16);

    auto* ov = card(side);
    auto* ovl = new QVBoxLayout(ov);
    ovl->setContentsMargins(18, 16, 18, 18);
    ovl->setSpacing(12);
    auto* ovh = new QHBoxLayout();
    ovh->addWidget(label(QCoreApplication::translate("calldesk", "今日概览"), 13.5, 600));
    ovh->addStretch(1);
    stat_date_ = label(QCoreApplication::translate("calldesk", "实时"), 11.5, 400, "#8B99AD", ov);
    ovh->addWidget(stat_date_);
    ovl->addLayout(ovh);
    auto* stats = new QHBoxLayout();
    stats->setSpacing(8);
    auto add_stat = [&](const QString& cap, QLabel*& value_out) {
        auto* col = new QVBoxLayout();
        col->setSpacing(2);
        value_out = label(QStringLiteral("0"), 24, 700, "#16233A", ov);
        col->addWidget(value_out);
        col->addWidget(label(cap, 11, 400, "#7B8BA3", ov));
        stats->addLayout(col, 1);
    };
    add_stat(QCoreApplication::translate("calldesk", "外呼次数"), stat_out_);
    add_stat(QCoreApplication::translate("calldesk", "接通率"), stat_rate_);
    add_stat(QCoreApplication::translate("calldesk", "平均通话"), stat_avg_);
    ovl->addLayout(stats);
    sv->addWidget(ov);

    auto* rc = card(side);
    auto* rv = new QVBoxLayout(rc);
    rv->setContentsMargins(18, 16, 18, 14);
    rv->setSpacing(8);
    auto* rh = new QHBoxLayout();
    rh->addWidget(label(QCoreApplication::translate("calldesk", "最近通话"), 13.5, 600));
    rh->addStretch(1);
    auto* more = btn(QCoreApplication::translate("calldesk", "全部 ›"), "link", rc);
    more->setFocusPolicy(Qt::NoFocus);
    connect(more, &QPushButton::clicked, this, [this]() {
        if (host_) host_->navigate("history");
    });
    rh->addWidget(more);
    rv->addLayout(rh);
    recent_box_ = new QWidget(rc);
    auto* rbl = new QVBoxLayout(recent_box_);
    rbl->setContentsMargins(0, 0, 0, 0);
    rbl->setSpacing(2);
    rv->addWidget(recent_box_);
    rv->addStretch(1);
    sv->addWidget(rc);
    sv->addStretch(1);
    root->addWidget(side);

    connect(input_, &QLineEdit::textEdited, this, [this](const QString& t) { on_text_edited(t); });
    connect(input_, &QLineEdit::returnPressed, this, [this]() { do_dial(); });
    connect(bs, &QPushButton::clicked, this, [this]() { do_backspace(); });
    connect(call_btn_, &QPushButton::clicked, this, [this]() { do_dial(); });
    connect(account_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!ctrl_) return;
        const std::string id = ss(account_->currentData().toString());
        if (id.empty()) {
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "无可用线路"), "gray");
            return;
        }
        const sip::RegRuntime rt = ctrl_->sip().registration(id);
        QString codec = QStringLiteral("G.711A");
        sip::Account acc;
        if (ctrl_->accounts().get(id, acc) && !acc.codecs.empty()) {
            const std::string& c0 = acc.codecs.front();
            if (c0 == "PCMA") codec = QStringLiteral("G.711A");
            else if (c0 == "PCMU") codec = QStringLiteral("G.711U");
            else if (c0 == "opus") codec = QStringLiteral("Opus");
            else codec = qs(c0);
        }
        if (rt.state == sip::RegState::Registered)
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "● 已注册 · %1").arg(codec), "green");
        else if (rt.state == sip::RegState::Registering)
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "注册中…"), "amber");
        else if (rt.state == sip::RegState::Failed || rt.state == sip::RegState::Expired)
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "注册失败"), "red");
        else
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "未启用"), "gray");
    });
    refresh();
}

QString DialerView::raw_number() const {
    return qs(sanitize_dial_input(ss(input_->text())));
}

void DialerView::on_text_edited(const QString& text) {
    if (formatting_) return;
    const std::string raw = sanitize_dial_input(ss(text));
    QString disp = qs(format_dial_display(raw));
    if (disp.size() > 34) disp = disp.left(34);
    if (disp != text) {
        formatting_ = true;
        input_->setText(disp);
        input_->setCursorPosition(disp.size());
        formatting_ = false;
    }
}

void DialerView::append_key(const QString& k) {
    std::string raw = sanitize_dial_input(ss(input_->text())) + ss(k);
    if (raw.size() > 24) return;
    formatting_ = true;
    input_->setText(qs(format_dial_display(raw)));
    input_->setCursorPosition(input_->text().size());
    formatting_ = false;
}

void DialerView::do_backspace() {
    std::string raw = sanitize_dial_input(ss(input_->text()));
    if (raw.empty()) return;
    raw.pop_back();
    formatting_ = true;
    input_->setText(qs(format_dial_display(raw)));
    input_->setCursorPosition(input_->text().size());
    formatting_ = false;
}

void DialerView::do_dial() {
    const QString raw = raw_number();
    if (raw.isEmpty()) {
        host_->toast(QCoreApplication::translate("calldesk", "请输入号码"), true);
        return;
    }
    if (!is_valid_dial_number(ss(raw))) {
        host_->toast(QCoreApplication::translate("calldesk", "号码格式不正确：仅支持数字、*、# 与 +"), true);
        return;
    }
    const std::string acc_id = ss(account_->currentData().toString());
    if (acc_id.empty()) {
        host_->toast(QCoreApplication::translate("calldesk", "没有可用的外呼线路，请先在「账号与线路」启用线路"), true);
        return;
    }
    const sip::RegRuntime rt = ctrl_->sip().registration(acc_id);
    if (rt.state != sip::RegState::Registered) {
        host_->toast(QCoreApplication::translate("calldesk", "线路未注册，无法呼叫"), true);
        return;
    }
    host_->dial_number(raw, qs(acc_id));
}

void DialerView::refresh() {
    if (!ctrl_) return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    if (stat_date_) stat_date_->setText(fmt_month_day(now) + QCoreApplication::translate("calldesk", " 实时"));

    const TodayStats st = ctrl_->records().stats_today(now);
    stat_out_->setText(QString::number(st.outbound_count));
    stat_rate_->setText(QStringLiteral("%1%").arg(st.answer_rate_percent));
    stat_avg_->setText(dur_sec(st.avg_duration_sec));

    // 线路下拉
    const QString keep = account_->currentData().toString();
    const auto accounts = ctrl_->accounts().list_all();
    QString default_label;
    {
        QSignalBlocker blk(account_);
        account_->clear();
        for (const auto& a : accounts) {
            if (!a.enabled) continue;
            const QString name = qs(a.name.empty() ? a.username : a.name);
            const bool is_default = a.is_default_outbound;
            account_->addItem(is_default ? name + QCoreApplication::translate("calldesk", "（默认）") : name, qs(a.id));
            if (is_default) default_label = qs(a.id);
        }
        if (account_->count() == 0) account_->addItem(QCoreApplication::translate("calldesk", "暂无可用线路"), QString());
        int idx = account_->findData(keep);
        if (idx < 0) idx = account_->findData(default_label);
        if (idx < 0) idx = 0;
        account_->setCurrentIndex(idx);
    }
    account_->setEnabled(account_->count() > 0 && !account_->currentData().toString().isEmpty());
    {
        const std::string id = ss(account_->currentData().toString());
        if (id.empty()) {
            set_chip(reg_chip_, QCoreApplication::translate("calldesk", "无可用线路"), "gray");
        } else {
            const sip::RegRuntime rt = ctrl_->sip().registration(id);
            QString codec = QStringLiteral("G.711A");
            sip::Account acc;
            if (ctrl_->accounts().get(id, acc) && !acc.codecs.empty()) {
                const std::string& c0 = acc.codecs.front();
                if (c0 == "PCMA") codec = QStringLiteral("G.711A");
                else if (c0 == "PCMU") codec = QStringLiteral("G.711U");
                else if (c0 == "opus") codec = QStringLiteral("Opus");
                else codec = qs(c0);
            }
            if (rt.state == sip::RegState::Registered)
                set_chip(reg_chip_, QCoreApplication::translate("calldesk", "● 已注册 · %1").arg(codec), "green");
            else if (rt.state == sip::RegState::Registering)
                set_chip(reg_chip_, QCoreApplication::translate("calldesk", "注册中…"), "amber");
            else if (rt.state == sip::RegState::Failed || rt.state == sip::RegState::Expired)
                set_chip(reg_chip_, QCoreApplication::translate("calldesk", "注册失败"), "red");
            else
                set_chip(reg_chip_, QCoreApplication::translate("calldesk", "未启用"), "gray");
        }
    }

    // 最近通话
    if (auto* lay = qobject_cast<QVBoxLayout*>(recent_box_->layout())) {
        while (QLayoutItem* it = lay->takeAt(0)) {
            if (it->widget()) it->widget()->deleteLater();
            delete it;
        }
        const auto rows = ctrl_->records().recent(4);
        if (rows.empty()) {
            auto* empty = label(QCoreApplication::translate("calldesk", "暂无通话记录，完成一通电话后会显示在这里"), 12, 400, "#8B99AD",
                                recent_box_);
            empty->setWordWrap(true);
            empty->setContentsMargins(2, 8, 2, 8);
            lay->addWidget(empty);
        }
        for (const auto& rec : rows) {
            const QString name = rec.contact_name.empty() ? qs(format_dial_display(rec.number))
                                                           : qs(rec.contact_name);
            auto* row = new QPushButton(recent_box_);
            row->setObjectName("quickRow");
            row->setFixedHeight(52);
            row->setCursor(Qt::PointingHandCursor);
            row->setFocusPolicy(Qt::NoFocus);
            auto* rl = new QHBoxLayout(row);
            rl->setContentsMargins(4, 4, 2, 4);
            rl->setSpacing(8);
            auto* av = new Avatar(initials_of(rec.contact_name, rec.number), 28, row);
            const auto colors = avatar_colors(rec.contact_name.empty() ? rec.number : rec.contact_name);
            av->set_colors(colors.first, colors.second);
            av->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            rl->addWidget(av);
            auto* tv = new QVBoxLayout();
            tv->setContentsMargins(0, 0, 0, 0);
            tv->setSpacing(1);
            auto* nh = new QHBoxLayout();
            nh->setContentsMargins(0, 0, 0, 0);
            nh->setSpacing(4);
            auto* nl = new QLabel(name, row);
            nl->setStyleSheet("font-size:12.5px; font-weight:600; color:#16233A; background:transparent;");
            nl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            nh->addWidget(nl);
            auto* rc_chip = chip(result_label(rec.result), result_chip_kind(rec.result), row);
            rc_chip->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            nh->addWidget(rc_chip);
            nh->addStretch(1);
            tv->addLayout(nh);
            QString sub = fmt_record_time(rec.started_at, now) + QStringLiteral(" · ");
            if (rec.duration_sec > 0) sub += dur_sec(rec.duration_sec) + QStringLiteral(" · ");
            else sub += result_label(rec.result) + QStringLiteral(" · ");
            sub += dir_label(rec.direction);
            auto* sl = new QLabel(sub, row);
            sl->setStyleSheet("font-size:11px; color:#7B8BA3; background:transparent;");
            sl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            tv->addWidget(sl);
            rl->addLayout(tv, 1);
            auto* act = new QPushButton(QStringLiteral("☎"), row);
            act->setProperty("kind", "ghost");
            act->setFixedSize(30, 30);
            act->setCursor(Qt::PointingHandCursor);
            act->setFocusPolicy(Qt::NoFocus);
            act->setToolTip(QCoreApplication::translate("calldesk", "回拨：填入号码"));
            rl->addWidget(act);

            const QString fill = qs(format_dial_display(rec.number));
            auto fill_input = [this, fill]() {
                input_->setText(fill);
                input_->setFocus();
                input_->setCursorPosition(input_->text().size());
                refresh();
            };
            connect(row, &QPushButton::clicked, this, fill_input);
            connect(act, &QPushButton::clicked, this, fill_input);
            lay->addWidget(row);
        }
    }
}

}  // namespace calldesk::ui
