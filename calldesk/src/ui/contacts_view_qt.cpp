// SPDX-License-Identifier: GPL-3.0-or-later
// 联系人：标签筛选/搜索/导入/新建、客户详情（拨打/最近通话）、同事详情（可接 AI 转人工开关/拨打分机）
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

namespace {

QString type_label_of(const Contact& c) {
    if (c.type == "colleague") return QCoreApplication::translate("calldesk", "同事");
    if (c.type == "vip") return QStringLiteral("VIP");
    return QCoreApplication::translate("calldesk", "客户");
}

const char* type_chip_kind(const Contact& c) {
    if (c.type == "colleague") return "blue";
    if (c.type == "vip") return "amber";
    return "gray";
}

QString kv(const QString& k, const QString& v) {
    return QStringLiteral("<tr><td width='92' valign='top' style='color:#8B99AD; font-size:11.5px; padding:5px 0'>%1</td>"
                          "<td valign='top' style='color:#16233A; font-size:12.5px; padding:5px 0'>%2</td></tr>")
        .arg(k.toHtmlEscaped(), v);
}

}  // namespace

ContactsView::ContactsView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(22, 20, 22, 16);
    v->setSpacing(14);

    // 工具条
    auto* tb = new QHBoxLayout();
    tb->setSpacing(10);
    auto* segw = new QFrame(this);
    segw->setProperty("segwrap", true);
    auto* sh = new QHBoxLayout(segw);
    sh->setContentsMargins(3, 3, 3, 3);
    sh->setSpacing(2);
    struct TabDef {
        const char* id;
        const char* label;
    };
    const TabDef defs[] = {{"all", QT_TRANSLATE_NOOP("calldesk", "全部")}, {"customer", QT_TRANSLATE_NOOP("calldesk", "客户")}, {"vip", "VIP"},
                           {"colleague", QT_TRANSLATE_NOOP("calldesk", "同事")}, {"whitelist", QT_TRANSLATE_NOOP("calldesk", "AI 白名单")}};
    for (const auto& d : defs) {
        auto* b = btn(QCoreApplication::translate("calldesk", d.label), "tab", segw);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(30);
        const QString id = QString::fromUtf8(d.id);
        if (id == "all") b->setChecked(true);
        connect(b, &QPushButton::clicked, this, [this, id]() {
            tab_ = id;
            reload();
        });
        sh->addWidget(b);
        tabs_.append(b);
    }
    tb->addWidget(segw);
    search_edit_ = new QLineEdit(this);
    search_edit_->setPlaceholderText(QCoreApplication::translate("calldesk", "搜索姓名、号码、公司"));
    search_edit_->setClearButtonEnabled(true);
    search_edit_->setFixedWidth(220);
    tb->addWidget(search_edit_);
    tb->addStretch(1);
    auto* import_btn = btn(QCoreApplication::translate("calldesk", "导入"), "ghost", this);
    auto* new_btn = btn(QCoreApplication::translate("calldesk", "新建联系人"), "primary", this);
    import_btn->setFocusPolicy(Qt::NoFocus);
    new_btn->setFocusPolicy(Qt::NoFocus);
    tb->addWidget(import_btn);
    tb->addWidget(new_btn);
    v->addLayout(tb);

    // 主体
    auto* main = new QHBoxLayout();
    main->setSpacing(16);
    auto* lc = card(this);
    lc->setFixedWidth(388);
    auto* lv = new QVBoxLayout(lc);
    lv->setContentsMargins(12, 12, 12, 12);
    lv->setSpacing(6);
    auto* area = new QScrollArea(lc);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_box_ = new QWidget(area);
    auto* lbl = new QVBoxLayout(list_box_);
    lbl->setContentsMargins(0, 0, 6, 0);
    lbl->setSpacing(6);
    area->setWidget(list_box_);
    lv->addWidget(area, 1);
    main->addWidget(lc);

    auto* rc = card(this);
    auto* rv = new QVBoxLayout(rc);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(0);
    detail_ = new QStackedWidget(rc);
    rv->addWidget(detail_);
    main->addWidget(rc, 1);
    v->addLayout(main, 1);

    // ---- 页 0：空状态 ----
    auto* pageEmpty = new QWidget(detail_);
    auto* ev = new QVBoxLayout(pageEmpty);
    ev->setAlignment(Qt::AlignCenter);
    empty_detail_ = label(QCoreApplication::translate("calldesk", "选择一位联系人查看详情"), 14, 500, "#8B99AD", pageEmpty);
    empty_detail_->setAlignment(Qt::AlignCenter);
    ev->addWidget(empty_detail_);
    detail_->addWidget(pageEmpty);

    // ---- 页 1：客户详情 ----
    auto* pageCust = new QWidget(detail_);
    auto* cv = new QVBoxLayout(pageCust);
    cv->setContentsMargins(24, 22, 24, 22);
    cv->setSpacing(12);
    auto* ch = new QHBoxLayout();
    ch->setSpacing(10);
    cust_avatar_ = new Avatar(QCoreApplication::translate("calldesk", "客"), 52, pageCust);
    ch->addWidget(cust_avatar_);
    auto* ctv = new QVBoxLayout();
    ctv->setContentsMargins(0, 0, 0, 0);
    ctv->setSpacing(4);
    auto* cnh = new QHBoxLayout();
    cnh->setSpacing(6);
    cust_name_ = label(QString(), 19, 700, "#16233A", pageCust);
    cust_label_ = chip(QCoreApplication::translate("calldesk", "客户"), "gray", pageCust);
    cust_white_ = chip(QCoreApplication::translate("calldesk", "AI 白名单"), "purple", pageCust);
    cnh->addWidget(cust_name_);
    cnh->addWidget(cust_label_);
    cnh->addWidget(cust_white_);
    cnh->addStretch(1);
    ctv->addLayout(cnh);
    cust_sub_ = label(QString(), 12, 400, "#7B8BA3", pageCust);
    ctv->addWidget(cust_sub_);
    ch->addLayout(ctv, 1);
    auto* c_edit = btn(QCoreApplication::translate("calldesk", "编辑"), "ghost", pageCust);
    auto* c_del = btn(QCoreApplication::translate("calldesk", "删除"), "dangerGhost", pageCust);
    cust_call_ = btn(QCoreApplication::translate("calldesk", "拨打"), "primary", pageCust);
    for (auto* b : {c_edit, c_del, cust_call_}) {
        b->setFixedHeight(34);
        b->setFocusPolicy(Qt::NoFocus);
        ch->addWidget(b, 0, Qt::AlignTop);
    }
    cv->addLayout(ch);
    cv->addWidget(hline(pageCust));
    cust_info_ = new QLabel(pageCust);
    cust_info_->setTextFormat(Qt::RichText);
    cust_info_->setWordWrap(true);
    cust_info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cust_info_->setStyleSheet("font-size:12.5px; color:#16233A; background:transparent;");
    cv->addWidget(cust_info_);
    cv->addWidget(label(QCoreApplication::translate("calldesk", "最近通话"), 13, 600, "#16233A", pageCust));
    cust_recent_ = new QLabel(pageCust);
    cust_recent_->setTextFormat(Qt::RichText);
    cust_recent_->setWordWrap(true);
    cust_recent_->setStyleSheet("font-size:12.5px; color:#33455F; background:transparent;");
    cv->addWidget(cust_recent_);
    cv->addStretch(1);
    detail_->addWidget(pageCust);

    // ---- 页 2：同事详情 ----
    auto* pageAgent = new QWidget(detail_);
    auto* av = new QVBoxLayout(pageAgent);
    av->setContentsMargins(24, 22, 24, 22);
    av->setSpacing(12);
    auto* ah = new QHBoxLayout();
    ah->setSpacing(10);
    agent_avatar_ = new Avatar(QCoreApplication::translate("calldesk", "同"), 52, pageAgent);
    ah->addWidget(agent_avatar_);
    auto* atv = new QVBoxLayout();
    atv->setContentsMargins(0, 0, 0, 0);
    atv->setSpacing(4);
    auto* anh = new QHBoxLayout();
    anh->setSpacing(6);
    agent_name_ = label(QString(), 19, 700, "#16233A", pageAgent);
    agent_state_chip_ = chip(QCoreApplication::translate("calldesk", "可接 AI 转人工"), "purple", pageAgent);
    anh->addWidget(agent_name_);
    anh->addWidget(agent_state_chip_);
    anh->addStretch(1);
    atv->addLayout(anh);
    agent_sub_ = label(QString(), 12, 400, "#7B8BA3", pageAgent);
    atv->addWidget(agent_sub_);
    ah->addLayout(atv, 1);
    auto* a_edit = btn(QCoreApplication::translate("calldesk", "编辑"), "ghost", pageAgent);
    auto* a_del = btn(QCoreApplication::translate("calldesk", "删除"), "dangerGhost", pageAgent);
    agent_call_ = btn(QCoreApplication::translate("calldesk", "拨打分机"), "primary", pageAgent);
    for (auto* b : {a_edit, a_del, agent_call_}) {
        b->setFixedHeight(34);
        b->setFocusPolicy(Qt::NoFocus);
        ah->addWidget(b, 0, Qt::AlignTop);
    }
    av->addLayout(ah);
    av->addWidget(hline(pageAgent));
    agent_grid_ = new QLabel(pageAgent);
    agent_grid_->setTextFormat(Qt::RichText);
    agent_grid_->setWordWrap(true);
    agent_grid_->setStyleSheet("font-size:12.5px; color:#16233A; background:transparent;");
    av->addWidget(agent_grid_);

    auto* hand = new QFrame(pageAgent);
    hand->setProperty("soft", true);
    auto* hl = new QVBoxLayout(hand);
    hl->setContentsMargins(14, 12, 14, 12);
    hl->setSpacing(8);
    auto* hh = new QHBoxLayout();
    hh->setSpacing(8);
    hh->addWidget(label(QCoreApplication::translate("calldesk", "可接 AI 转人工"), 13.5, 600, "#16233A", hand));
    hh->addStretch(1);
    handover_switch_ = new Switch(hand);
    handover_switch_->set_ai(true);
    handover_switch_->setFocusPolicy(Qt::NoFocus);
    hh->addWidget(handover_switch_);
    hl->addLayout(hh);
    auto* hand_desc = label(QCoreApplication::translate("calldesk", "开启后会出现在「AI 接入 → 默认转人工目标」候选中，AI 也可通过 Client Tool "
                               "transfer_to_contact 按姓名 / 分机转接到此联系人"),
                            11.5, 400, "#5A6B83", hand);
    hand_desc->setWordWrap(true);
    hl->addWidget(hand_desc);
    handover_hint_ = label(QString(), 11.5, 400, "#7B8BA3", hand);
    handover_hint_->setWordWrap(true);
    hl->addWidget(handover_hint_);
    av->addWidget(hand);
    av->addStretch(1);
    detail_->addWidget(pageAgent);

    // 信号
    connect(search_edit_, &QLineEdit::textChanged, this, [this](const QString&) { debounce_->start(); });
    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(250);
    connect(debounce_, &QTimer::timeout, this, [this]() {
        search_ = search_edit_->text().trimmed();
        reload();
    });
    connect(import_btn, &QPushButton::clicked, this, [this]() { import_csv(); });
    connect(new_btn, &QPushButton::clicked, this, [this]() { open_contact_dialog(std::string(), true); });
    connect(c_edit, &QPushButton::clicked, this, [this]() { open_contact_dialog(selected_id_, false); });
    connect(a_edit, &QPushButton::clicked, this, [this]() { open_contact_dialog(selected_id_, false); });
    connect(c_del, &QPushButton::clicked, this, [this]() {
        if (selected_id_.empty() || !ctrl_) return;
        Contact c;
        const QString nm = ctrl_->contacts().get(selected_id_, c) ? qs(c.name) : QCoreApplication::translate("calldesk", "该联系人");
        if (QMessageBox::question(this, QCoreApplication::translate("calldesk", "删除联系人"),
                                  QCoreApplication::translate("calldesk", "确定删除联系人「%1」？此操作不可撤销。").arg(nm)) != QMessageBox::Yes)
            return;
        std::string err;
        if (ctrl_->contacts().remove(selected_id_, &err)) {
            host_->toast(QCoreApplication::translate("calldesk", "联系人已删除"));
            selected_id_.clear();
            loaded_list_sig_.clear();
            host_->refresh_all();
        } else {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "删除失败").toStdString() : err), true);
        }
    });
    connect(a_del, &QPushButton::clicked, this, [this]() {
        if (selected_id_.empty() || !ctrl_) return;
        Contact c;
        const QString nm = ctrl_->contacts().get(selected_id_, c) ? qs(c.name) : QCoreApplication::translate("calldesk", "该联系人");
        if (QMessageBox::question(this, QCoreApplication::translate("calldesk", "删除同事"),
                                  QCoreApplication::translate("calldesk", "确定删除同事「%1」？删除后其不再出现在 AI 转人工候选中。").arg(nm)) !=
            QMessageBox::Yes)
            return;
        std::string err;
        if (ctrl_->contacts().remove(selected_id_, &err)) {
            host_->toast(QCoreApplication::translate("calldesk", "联系人已删除"));
            selected_id_.clear();
            loaded_list_sig_.clear();
            host_->refresh_all();
        } else {
            host_->toast(qs(err.empty() ? QCoreApplication::translate("calldesk", "删除失败").toStdString() : err), true);
        }
    });
    connect(cust_call_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        Contact c;
        if (!ctrl_->contacts().get(selected_id_, c)) return;
        const std::string num = c.number.empty() ? c.ext : c.number;
        if (num.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "该联系人没有可拨打的号码"), true);
            return;
        }
        host_->dial_number(qs(num));
    });
    connect(agent_call_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_) return;
        Contact c;
        if (!ctrl_->contacts().get(selected_id_, c)) return;
        if (c.ext.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "该同事未填写分机号"), true);
            return;
        }
        host_->dial_number(qs(c.ext));
    });
    connect(handover_switch_, &Switch::toggled, this, [this](bool on) {
        if (loading_detail_ || !ctrl_ || selected_id_.empty()) return;
        const int64_t now = QDateTime::currentMSecsSinceEpoch();
        const HandoverToggleResult res = ctrl_->contacts().set_ai_handover(selected_id_, on, now);
        if (!res.ok) {
            host_->toast(qs(res.error.empty() ? QCoreApplication::translate("calldesk", "保存失败").toStdString() : res.error), true);
            show_contact(selected_id_);
            return;
        }
        if (!res.toast.empty()) host_->toast(qs(res.toast));
        host_->refresh_all();
        show_contact(selected_id_);
    });
    detail_->setCurrentIndex(0);
    reload();
}

void ContactsView::reload() {
    if (!ctrl_) return;
    ContactQuery q;
    q.tab = ss(tab_);
    q.search = ss(search_);
    q.limit = 300;
    q.offset = 0;
    const auto rows = ctrl_->contacts().list(q);
    QString sig = tab_ + QStringLiteral("|") + search_ + QStringLiteral("|") + QString::number(rows.size());
    for (const auto& c : rows)
        sig += QStringLiteral("|") + qs(c.id) + (c.ai_handover ? QStringLiteral("h") : QString()) +
               (c.ai_whitelist ? QStringLiteral("w") : QString());
    if (sig == loaded_list_sig_) return;
    loaded_list_sig_ = sig;

    auto* lay = qobject_cast<QVBoxLayout*>(list_box_->layout());
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    bool selected_found = false;
    if (!rows.empty() && selected_id_.empty()) {
        selected_id_ = rows.front().id;
        selected_found = true;
    }
    for (const auto& c : rows) {
        if (c.id == selected_id_) selected_found = true;
        auto* row = new QPushButton(list_box_);
        row->setProperty("recRow", true);
        row->setProperty("active", c.id == selected_id_);
        row->setProperty("ctId", qs(c.id));
        row->setFixedHeight(58);
        row->setCursor(Qt::PointingHandCursor);
        row->setFocusPolicy(Qt::NoFocus);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(10, 6, 10, 6);
        rl->setSpacing(8);
        auto* av = new Avatar(initials_of(c.name, c.number), 32, row);
        const auto colors = avatar_colors(c.name.empty() ? c.number : c.name);
        av->set_colors(colors.first, colors.second);
        av->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        rl->addWidget(av);
        auto* tv = new QVBoxLayout();
        tv->setContentsMargins(0, 0, 0, 0);
        tv->setSpacing(2);
        auto* nh = new QHBoxLayout();
        nh->setContentsMargins(0, 0, 0, 0);
        nh->setSpacing(5);
        auto* nl = new QLabel(qs(c.name), row);
        nl->setStyleSheet("font-size:12.5px; font-weight:600; color:#16233A; background:transparent;");
        nl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nh->addWidget(nl);
        auto* lc = chip(type_label_of(c), type_chip_kind(c), row);
        lc->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nh->addWidget(lc);
        nh->addStretch(1);
        tv->addLayout(nh);
        QString sub;
        if (c.type == "colleague") {
            sub = QCoreApplication::translate("calldesk", "分机 %1").arg(c.ext.empty() ? QStringLiteral("—") : qs(c.ext));
            if (!c.group_name.empty()) sub += QStringLiteral(" · ") + qs(c.group_name);
        } else {
            sub = qs(format_dial_display(c.number));
            if (!c.company.empty()) sub += QStringLiteral(" · ") + qs(c.company);
        }
        auto* sl = new QLabel(sub, row);
        sl->setStyleSheet("font-size:11px; color:#7B8BA3; background:transparent;");
        sl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tv->addWidget(sl);
        rl->addLayout(tv, 1);
        if (c.ai_whitelist) {
            auto* wc = chip(QCoreApplication::translate("calldesk", "AI 白名单"), "purple", row);
            wc->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            rl->addWidget(wc);
        } else if (c.ai_handover) {
            auto* hc = chip(QCoreApplication::translate("calldesk", "可接 AI 转人工"), "purple", row);
            hc->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            rl->addWidget(hc);
        }
        const std::string cid = c.id;
        connect(row, &QPushButton::clicked, this, [this, cid]() {
            selected_id_ = cid;
            const auto buttons = list_box_->findChildren<QPushButton*>();
            for (QPushButton* b : buttons) {
                if (!b->property("recRow").toBool()) continue;
                const bool active = b->property("ctId").toString() == qs(cid);
                if (b->property("active").toBool() != active) set_prop(b, "active", active);
            }
            show_contact(cid);
        });
        lay->addWidget(row);
    }
    if (rows.empty()) {
        auto* empty = label(QCoreApplication::translate("calldesk", "没有符合条件的联系人"), 12, 400, "#8B99AD", list_box_);
        empty->setAlignment(Qt::AlignCenter);
        empty->setContentsMargins(0, 30, 0, 0);
        lay->addWidget(empty);
    }
    lay->addStretch(1);

    if (selected_found && !selected_id_.empty())
        show_contact(selected_id_);
    else if (rows.empty()) {
        selected_id_.clear();
        detail_->setCurrentIndex(0);
    }
}

void ContactsView::show_contact(const std::string& id) {
    if (!ctrl_) return;
    Contact c;
    if (!ctrl_->contacts().get(id, c)) {
        detail_->setCurrentIndex(0);
        return;
    }
    loading_detail_ = true;
    selected_id_ = id;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const std::string key_seed = c.name.empty() ? c.number : c.name;
    if (c.type == "colleague") {
        detail_->setCurrentIndex(2);
        agent_avatar_->set_text(initials_of(c.name, c.ext));
        const auto colors = avatar_colors(key_seed);
        agent_avatar_->set_colors(colors.first, colors.second);
        agent_name_->setText(qs(c.name));
        if (c.ai_handover)
            set_chip(agent_state_chip_, QCoreApplication::translate("calldesk", "可接 AI 转人工"), "purple");
        else
            set_chip(agent_state_chip_, QCoreApplication::translate("calldesk", "未开通 AI 转人工"), "gray");
        agent_sub_->setText(QCoreApplication::translate("calldesk", "分机 %1 · %2 · 中心坐席")
                                .arg(c.ext.empty() ? QStringLiteral("—") : qs(c.ext),
                                     c.group_name.empty() ? QCoreApplication::translate("calldesk", "未分组") : qs(c.group_name)));

        // 今日接通统计（本机记录按分机匹配）
        int today_connected = 0;
        {
            CallRecordQuery rq;
            rq.search = c.ext;
            rq.limit = 200;
            rq.from_ms = start_of_day_local(now);
            for (const auto& r : ctrl_->records().list(rq))
                if (r.duration_sec > 0) ++today_connected;
        }
        QString html = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0'>");
        html += kv(QCoreApplication::translate("calldesk", "分机号"), c.ext.empty() ? QStringLiteral("—") : qs(c.ext));
        html += kv(QCoreApplication::translate("calldesk", "所属技能组"), c.group_name.empty() ? QStringLiteral("—") : qs(c.group_name));
        html += kv(QCoreApplication::translate("calldesk", "当前状态"), QCoreApplication::translate("calldesk", "空闲 · 可接转接"));
        html += kv(QCoreApplication::translate("calldesk", "今日接通"), QCoreApplication::translate("calldesk", "%1 通").arg(today_connected));
        if (!c.number.empty()) html += kv(QCoreApplication::translate("calldesk", "手机号码"), qs(format_dial_display(c.number)));
        html += kv(QCoreApplication::translate("calldesk", "联系人编号"),
                   QStringLiteral("<span style='font-family:Menlo,monospace'>%1</span>").arg(qs(c.id)));
        if (!c.note.empty()) html += kv(QCoreApplication::translate("calldesk", "备注"), qs(c.note).toHtmlEscaped());
        html += QStringLiteral("</table>");
        agent_grid_->setText(html);

        handover_switch_->set_checked_silent(c.ai_handover);
        const std::string def = ctrl_->settings().get_string("ai.handover_target", "8005");
        if (c.ai_handover && !c.ext.empty() && def == c.ext) {
            handover_hint_->setText(QCoreApplication::translate("calldesk", "当前为 AI 默认转人工目标；AI 无法处理或客户要求转人工时会转接到此联系人，"
                                       "也可由 AI 通过 transfer_to_contact 转接。"));
        } else if (c.ai_handover) {
            handover_hint_->setText(QCoreApplication::translate("calldesk", "已加入 AI 转人工候选；AI 可通过 transfer_to_contact 按姓名 / 分机转接到此联系人，"
                                       "也可在「AI 接入 → 自动策略」中设为默认目标。"));
        } else {
            handover_hint_->setText(QCoreApplication::translate("calldesk", "未开启时不会出现在 AI 转人工候选与转联系人名单中，AI 无法转接到此联系人。"));
        }
        agent_call_->setEnabled(!c.ext.empty());
    } else {
        detail_->setCurrentIndex(1);
        cust_avatar_->set_text(initials_of(c.name, c.number));
        const auto colors = avatar_colors(key_seed);
        cust_avatar_->set_colors(colors.first, colors.second);
        cust_name_->setText(qs(c.name));
        set_chip(cust_label_, type_label_of(c), type_chip_kind(c));
        set_visible(cust_white_, c.ai_whitelist);
        QString sub = qs(format_dial_display(c.number));
        if (!c.company.empty()) sub += QStringLiteral(" · ") + qs(c.company);
        sub += QStringLiteral(" · ") + qs(c.id);
        cust_sub_->setText(sub);

        QString tags;
        for (size_t i = 0; i < c.tags.size(); ++i) tags += (i ? QStringLiteral("、") : QString()) + qs(c.tags[i]);
        QString html = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0'>");
        html += kv(QCoreApplication::translate("calldesk", "手机号码"), qs(format_dial_display(c.number)));
        html += kv(QCoreApplication::translate("calldesk", "类型"), type_label_of(c));
        html += kv(QCoreApplication::translate("calldesk", "公司"), c.company.empty() ? QStringLiteral("—") : qs(c.company));
        html += kv(QCoreApplication::translate("calldesk", "职位"), c.title.empty() ? QStringLiteral("—") : qs(c.title));
        html += kv(QCoreApplication::translate("calldesk", "标签"), tags.isEmpty() ? QStringLiteral("—") : tags);
        html += kv(QCoreApplication::translate("calldesk", "备注"), c.note.empty() ? QStringLiteral("—") : qs(c.note).toHtmlEscaped());
        html += kv(QCoreApplication::translate("calldesk", "客户编号"),
                   QStringLiteral("<span style='font-family:Menlo,monospace'>%1</span>").arg(qs(c.id)));
        html += QStringLiteral("</table>");
        cust_info_->setText(html);

        // 最近 3 条通话
        CallRecordQuery rq;
        rq.search = c.number;
        rq.limit = 3;
        rq.descending = true;
        const auto recs = ctrl_->records().list(rq);
        if (recs.empty()) {
            cust_recent_->setText(QCoreApplication::translate("calldesk", "<span style='color:#8B99AD'>暂无通话记录</span>"));
        } else {
            QString rh;
            for (const auto& r : recs) {
                rh += QStringLiteral("<div style='margin-bottom:4px'>%1 · %2 · %3 · %4 · %5</div>")
                          .arg(fmt_record_time(r.started_at, now),
                               (r.direction == "in" ? QCoreApplication::translate("calldesk", "呼入") : QCoreApplication::translate("calldesk", "呼出")),
                               (r.duration_sec > 0 ? dur_sec(r.duration_sec) : QCoreApplication::translate("calldesk", "未接通")),
                               result_label(r.result).toHtmlEscaped(),
                               qs(r.account_id).toHtmlEscaped());
            }
            cust_recent_->setText(rh);
        }
        cust_call_->setEnabled(!c.number.empty());
    }
    loading_detail_ = false;
}

void ContactsView::open_contact_dialog(const std::string& id, bool is_new) {
    if (!ctrl_) return;
    Contact c;
    if (!is_new && !ctrl_->contacts().get(id, c)) return;

    QDialog dlg(this);
    dlg.setWindowTitle(is_new ? QCoreApplication::translate("calldesk", "新建联系人") : QCoreApplication::translate("calldesk", "编辑联系人"));
    dlg.setMinimumWidth(440);
    auto* root = new QVBoxLayout(&dlg);
    root->setContentsMargins(18, 16, 18, 14);
    root->setSpacing(10);
    auto* form = new QFormLayout();
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignLeft);
    auto* f_name = new QLineEdit(&dlg);
    f_name->setText(qs(c.name));
    auto* f_number = new QLineEdit(&dlg);
    f_number->setText(qs(c.number));
    f_number->setPlaceholderText(QCoreApplication::translate("calldesk", "手机或座机号码"));
    auto* f_type = new QComboBox(&dlg);
    f_type->addItem(QCoreApplication::translate("calldesk", "客户（个人 / 企业）"), QStringLiteral("customer"));
    f_type->addItem(QStringLiteral("VIP"), QStringLiteral("vip"));
    f_type->addItem(QCoreApplication::translate("calldesk", "同事"), QStringLiteral("colleague"));
    if (c.type == "vip") f_type->setCurrentIndex(1);
    else if (c.type == "colleague") f_type->setCurrentIndex(2);
    auto* f_company = new QLineEdit(&dlg);
    f_company->setText(qs(c.company));
    auto* f_ext = new QLineEdit(&dlg);
    f_ext->setText(qs(c.ext));
    f_ext->setPlaceholderText(QCoreApplication::translate("calldesk", "同事分机（3–6 位数字）"));
    auto* f_group = new QLineEdit(&dlg);
    f_group->setText(qs(c.group_name));
    auto* f_tags = new QLineEdit(&dlg);
    {
        QString tags;
        for (size_t i = 0; i < c.tags.size(); ++i) tags += (i ? QStringLiteral("，") : QString()) + qs(c.tags[i]);
        f_tags->setText(tags);
    }
    f_tags->setPlaceholderText(QCoreApplication::translate("calldesk", "多个标签用逗号分隔"));
    auto* f_note = new QLineEdit(&dlg);
    f_note->setText(qs(c.note));
    auto* f_white = new QCheckBox(QCoreApplication::translate("calldesk", "加入 AI 白名单"), &dlg);
    f_white->setChecked(c.ai_whitelist);
    auto* f_hand = new QCheckBox(QCoreApplication::translate("calldesk", "可接 AI 转人工（仅同事生效）"), &dlg);
    f_hand->setChecked(c.ai_handover);
    auto sync_type = [f_type, f_hand, f_ext](int) {
        const bool col = f_type->currentData().toString() == QLatin1String("colleague");
        f_hand->setEnabled(col);
        f_ext->setEnabled(col);
    };
    QObject::connect(f_type, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, sync_type);
    sync_type(0);

    form->addRow(QCoreApplication::translate("calldesk", "姓名"), f_name);
    form->addRow(QCoreApplication::translate("calldesk", "号码"), f_number);
    form->addRow(QCoreApplication::translate("calldesk", "类型"), f_type);
    form->addRow(QCoreApplication::translate("calldesk", "公司"), f_company);
    form->addRow(QCoreApplication::translate("calldesk", "分机"), f_ext);
    form->addRow(QCoreApplication::translate("calldesk", "技能组"), f_group);
    form->addRow(QCoreApplication::translate("calldesk", "标签"), f_tags);
    form->addRow(QCoreApplication::translate("calldesk", "备注"), f_note);
    form->addRow(QString(), f_white);
    form->addRow(QString(), f_hand);
    root->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Save)->setText(QCoreApplication::translate("calldesk", "保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QCoreApplication::translate("calldesk", "取消"));
    root->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&]() {
        Contact out = c;
        out.name = ss(f_name->text().trimmed());
        out.number = ss(f_number->text().trimmed());
        out.type = ss(f_type->currentData().toString());
        out.company = ss(f_company->text().trimmed());
        out.ext = ss(f_ext->text().trimmed());
        out.group_name = ss(f_group->text().trimmed());
        out.note = ss(f_note->text().trimmed());
        out.ai_whitelist = f_white->isChecked();
        out.ai_handover = out.type == "colleague" && f_hand->isChecked();
        out.tags.clear();
        for (const QString& t : f_tags->text().split(QRegularExpression(QStringLiteral("[,，、;；]")))) {
            const QString tt = t.trimmed();
            if (!tt.isEmpty()) out.tags.push_back(ss(tt));
        }
        if (is_new) {
            out.id.clear();
            out.created_at = 0;
            out.updated_at = 0;
        } else {
            out.updated_at = QDateTime::currentMSecsSinceEpoch();
        }
        std::string err;
        if (!ctrl_->contacts().save(out, &err)) {
            QMessageBox::warning(&dlg, QCoreApplication::translate("calldesk", "保存失败"), qs(err.empty() ? QCoreApplication::translate("calldesk", "保存联系人失败").toStdString() : err));
            return;
        }
        host_->toast(is_new ? QCoreApplication::translate("calldesk", "联系人已创建") : QCoreApplication::translate("calldesk", "联系人已保存"));
        selected_id_ = out.id;
        loaded_list_sig_.clear();
        host_->refresh_all();
        dlg.accept();
    });
    dlg.exec();
}

void ContactsView::import_csv() {
    if (!ctrl_) return;
    const QString path = QFileDialog::getOpenFileName(this, QCoreApplication::translate("calldesk", "导入联系人 CSV"), QDir::homePath(),
                                                      QCoreApplication::translate("calldesk", "CSV / 文本文件 (*.csv *.txt);;所有文件 (*)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        host_->toast(QCoreApplication::translate("calldesk", "无法读取文件：%1").arg(f.errorString()), true);
        return;
    }
    const std::string text = f.readAll().toStdString();
    f.close();
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const ContactImportResult res = ctrl_->contacts().import_csv(text, now);
    if (res.imported == 0 && res.updated == 0 && res.failed > 0) {
        host_->toast(QCoreApplication::translate("calldesk", "导入失败：%1").arg(res.errors.empty() ? QCoreApplication::translate("calldesk", "文件格式不正确")
                                                                         : qs(res.errors.front())),
                     true);
    } else {
        host_->toast(QCoreApplication::translate("calldesk", "导入完成：新增 %1 · 更新 %2 · 重复 %3 · 失败 %4")
                         .arg(res.imported)
                         .arg(res.updated)
                         .arg(res.duplicated)
                         .arg(res.failed));
    }
    loaded_list_sig_.clear();
    host_->refresh_all();
}

void ContactsView::refresh() { reload(); }

}  // namespace calldesk::ui
