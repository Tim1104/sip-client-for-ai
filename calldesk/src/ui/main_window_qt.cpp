// SPDX-License-Identifier: GPL-3.0-or-later
// Qt 6 主窗口：侧栏 216px + 顶栏 62px + 内容区（8 视图）+ 浮层（来电弹屏 / 转接弹窗 / 详情抽屉 / Toast）
#include "ui/main_window_qt.h"

#include <algorithm>

#include <QApplication>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QUrl>
#include <QVBoxLayout>

#include "app/about_info.h"
#include "app/theme.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"

namespace calldesk::ui {

// ---------------- Toast ----------------

Toast::Toast(QWidget* parent) : QWidget(parent) {
    setObjectName("toastBox");
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(18, 10, 18, 10);
    lay->setSpacing(0);
    label_ = new QLabel(this);
    label_->setStyleSheet("color:#FFFFFF; font-size:12.5px; background:transparent;");
    lay->addWidget(label_);
    hide();
    hide_timer_.setSingleShot(true);
    connect(&hide_timer_, &QTimer::timeout, this, [this]() { hide(); });
}

void Toast::show_message(const QString& text, int duration_ms) {
    label_->setText(text);
    adjustSize();
    setFixedWidth(qMin(820, qMax(220, label_->sizeHint().width() + 44)));
    adjustSize();
    raise();
    show();
    hide_timer_.start(duration_ms);
}

// ---------------- MainWindow ----------------

namespace {
struct ViewMeta {
    const char* id;
    const char* title;
    const char* sub;
};
const ViewMeta kViews[] = {
    {"dialer", QT_TRANSLATE_NOOP("calldesk", "拨号工作台"), QT_TRANSLATE_NOOP("calldesk", "选择线路，发起人工外呼；接通后可由人工或 AI 接管")},
    {"call", QT_TRANSLATE_NOOP("calldesk", "通话中"), QT_TRANSLATE_NOOP("calldesk", "查看通话状态、控制媒体、转接与 AI 实时转写")},
    {"history", QT_TRANSLATE_NOOP("calldesk", "通话记录"), QT_TRANSLATE_NOOP("calldesk", "查询、筛选与导出历史通话，查看录音与转写详情")},
    {"recordings", QT_TRANSLATE_NOOP("calldesk", "录音与转写"), QT_TRANSLATE_NOOP("calldesk", "集中管理录音文件、转写全文与 AI 摘要")},
    {"contacts", QT_TRANSLATE_NOOP("calldesk", "联系人"), QT_TRANSLATE_NOOP("calldesk", "管理客户与同事；同事可设为 AI 转人工候选")},
    {"accounts", QT_TRANSLATE_NOOP("calldesk", "账号与线路"), QT_TRANSLATE_NOOP("calldesk", "配置多条 SIP 线路、注册状态与自动应答策略")},
    {"ai", QT_TRANSLATE_NOOP("calldesk", "AI 接入"), QT_TRANSLATE_NOOP("calldesk", "配置 AI 实时会话连接、自动接待与转人工策略")},
    {"settings", QT_TRANSLATE_NOOP("calldesk", "设置"), QT_TRANSLATE_NOOP("calldesk", "音频、录音、通知、邮件推送、遥测与诊断、软件更新")},
};
const ViewMeta* meta_for(const QString& id) {
    for (const auto& m : kViews)
        if (id == QLatin1String(m.id)) return &m;
    return &kViews[0];
}
}  // namespace

MainWindow::MainWindow(AppController* ctrl, QWidget* parent) : QMainWindow(parent), ctrl_(ctrl) {
    setWindowTitle(QCoreApplication::translate("calldesk", "CallDesk AI · AI 呼叫中心工作台"));
    resize(theme::kWindowBaseWidth, theme::kWindowBaseHeight);
    setMinimumSize(theme::kWindowMinWidth, theme::kWindowMinHeight);

    auto* root = new QWidget(this);
    root->setObjectName("appRoot");
    root->setAttribute(Qt::WA_StyledBackground, true);
    auto* hl = new QHBoxLayout(root);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(0);
    hl->addWidget(build_sidebar());

    auto* right = new QWidget(root);
    auto* vl = new QVBoxLayout(right);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);
    vl->addWidget(build_topbar());
    vl->addWidget(build_views(), 1);
    hl->addWidget(right, 1);
    setCentralWidget(root);

    // 遮罩（点击关闭抽屉/转接弹窗）
    auto* bd = new QPushButton(root);
    bd->setObjectName("backdrop");
    bd->setAttribute(Qt::WA_StyledBackground, true);
    bd->setFlat(true);
    bd->setFocusPolicy(Qt::NoFocus);
    bd->hide();
    connect(bd, &QPushButton::clicked, this, [this]() {
        if (drawer_ && drawer_->is_open()) drawer_->close_drawer();
        if (transfer_ && transfer_->isVisible()) transfer_->hide();
        if (backdrop_) backdrop_->hide();
    });
    backdrop_ = bd;

    incoming_ = new IncomingPopup(ctrl_, this, root);
    incoming_->hide();
    transfer_ = new TransferLayer(ctrl_, this, root);
    transfer_->hide();
    drawer_ = new RecordDrawer(ctrl_, this, root);
    drawer_->hide();
    toast_ = new Toast(root);
    toast_->hide();

    connect(&timer_, &QTimer::timeout, this, &MainWindow::on_tick);
    timer_.start(100);

    setup_tray();

    switch_view("dialer");
    refresh_shell();
    layout_overlays();
    if (ctrl_) ctrl_->set_listener(this);
}

MainWindow::~MainWindow() {
    timer_.stop();
    if (ctrl_) ctrl_->set_listener(nullptr);
}

QWidget* MainWindow::build_sidebar() {
    auto* side = new QFrame(this);
    side->setObjectName("sidebar");
    side->setAttribute(Qt::WA_StyledBackground, true);
    side->setFixedWidth(theme::kSidebarWidth);
    auto* v = new QVBoxLayout(side);
    v->setContentsMargins(14, 16, 14, 14);
    v->setSpacing(4);

    // 品牌
    auto* brand = new QWidget(side);
    auto* bh = new QHBoxLayout(brand);
    bh->setContentsMargins(6, 0, 0, 0);
    bh->setSpacing(10);
    auto* mark = new QLabel(QStringLiteral("C"), brand);
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedSize(34, 34);
    mark->setStyleSheet("background:#2563EB; color:#FFFFFF; border-radius:10px; font-size:17px; font-weight:700;");
    bh->addWidget(mark);
    auto* btxt = new QVBoxLayout();
    btxt->setContentsMargins(0, 0, 0, 0);
    btxt->setSpacing(1);
    auto* bname = new QLabel(QStringLiteral("CallDesk"), brand);
    bname->setStyleSheet("color:#FFFFFF; font-size:16px; font-weight:700; background:transparent;");
    auto* bsub = new QLabel(QCoreApplication::translate("calldesk", "AI 呼叫中心工作台"), brand);
    bsub->setStyleSheet("color:#8FA2BA; font-size:10.5px; background:transparent;");
    btxt->addWidget(bname);
    btxt->addWidget(bsub);
    bh->addLayout(btxt);
    bh->addStretch(1);
    v->addWidget(brand);
    v->addSpacing(10);

    auto add_group = [&](const QString& text) {
        auto* l = new QLabel(text, side);
        l->setStyleSheet("color:#5F7692; font-size:10.5px; font-weight:600; padding:8px 10px 4px 10px; background:transparent;");
        v->addWidget(l);
    };
    auto add_nav = [&](const QString& id, const QString& text) {
        auto* b = btn(text, "nav", side);
        b->setFixedHeight(36);
        b->setProperty("viewId", id);
        b->setProperty("active", false);
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QPushButton::clicked, this, [this, id]() { switch_view(id); });
        v->addWidget(b);
        nav_buttons_.append(b);
        nav_map_.append({id, b});
        return b;
    };

    add_group(QCoreApplication::translate("calldesk", "工作台"));
    add_nav("dialer", QCoreApplication::translate("calldesk", "拨号工作台"));
    nav_call_ = add_nav("call", QCoreApplication::translate("calldesk", "通话中"));
    add_nav("history", QCoreApplication::translate("calldesk", "通话记录"));
    add_nav("recordings", QCoreApplication::translate("calldesk", "录音与转写"));
    add_nav("contacts", QCoreApplication::translate("calldesk", "联系人"));
    add_group(QCoreApplication::translate("calldesk", "管理"));
    add_nav("accounts", QCoreApplication::translate("calldesk", "账号与线路"));
    nav_ai_ = add_nav("ai", QCoreApplication::translate("calldesk", "AI 接入"));
    add_nav("settings", QCoreApplication::translate("calldesk", "设置"));
    v->addStretch(1);

    // 底部坐席信息（由 refresh_shell 依据默认外呼账号动态填充）
    auto* me = new QWidget(side);
    auto* mh = new QHBoxLayout(me);
    mh->setContentsMargins(6, 0, 4, 0);
    mh->setSpacing(8);
    me_avatar_ = new Avatar(QCoreApplication::translate("calldesk", "座"), 30, me);
    me_avatar_->set_colors(QColor("#2B3D57"), QColor("#DDE7F4"));
    mh->addWidget(me_avatar_);
    auto* mtxt = new QVBoxLayout();
    mtxt->setContentsMargins(0, 0, 0, 0);
    mtxt->setSpacing(0);
    me_name_ = new QLabel(QCoreApplication::translate("calldesk", "未配置线路"), me);
    me_name_->setStyleSheet("color:#E6EEF9; font-size:12.5px; font-weight:600; background:transparent;");
    me_role_ = new QLabel(QCoreApplication::translate("calldesk", "坐席 · —"), me);
    me_role_->setStyleSheet("color:#8FA2BA; font-size:10.5px; background:transparent;");
    mtxt->addWidget(me_name_);
    mtxt->addWidget(me_role_);
    mh->addLayout(mtxt);
    mh->addStretch(1);
    me_state_ = new QLabel(QCoreApplication::translate("calldesk", "● 空闲"), me);
    me_state_->setStyleSheet("color:#5EE39A; font-size:11px; font-weight:500; background:transparent;");
    mh->addWidget(me_state_);
    v->addWidget(me);
    v->addSpacing(6);

    auto add_link = [&](const QString& text, const QString& view) {
        auto* b = new QPushButton(text, side);
        b->setProperty("sideLink", true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet("QPushButton { background:transparent; border:none; color:#8FA2BA; text-align:left; padding:4px 6px; font-size:11.5px; } QPushButton:hover { color:#DDE7F4; }");
        connect(b, &QPushButton::clicked, this, [this, view]() { switch_view(view); });
        v->addWidget(b);
    };
    add_link(QCoreApplication::translate("calldesk", "偏好设置"), QStringLiteral("settings"));
    add_link(QCoreApplication::translate("calldesk", "线路管理"), QStringLiteral("accounts"));
    return side;
}

QWidget* MainWindow::build_topbar() {
    auto* bar = new QFrame(this);
    bar->setObjectName("topbar");
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(theme::kTopbarHeight);
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(24, 0, 24, 0);
    h->setSpacing(10);

    auto* tv = new QVBoxLayout();
    tv->setContentsMargins(0, 0, 0, 0);
    tv->setSpacing(1);
    page_title_ = new QLabel(QCoreApplication::translate("calldesk", "拨号工作台"), bar);
    page_title_->setStyleSheet("color:#16233A; font-size:18px; font-weight:700; background:transparent;");
    page_sub_ = new QLabel(QString(), bar);
    page_sub_->setStyleSheet("color:#7B8BA3; font-size:11.5px; background:transparent;");
    tv->addWidget(page_title_);
    tv->addWidget(page_sub_);
    h->addLayout(tv);
    h->addStretch(1);

    line_pill_ = new QPushButton(bar);
    line_pill_->setObjectName("pillBtn");
    line_pill_->setCursor(Qt::PointingHandCursor);
    line_pill_->setFocusPolicy(Qt::NoFocus);
    line_pill_->setToolTip(QCoreApplication::translate("calldesk", "当前默认外呼线路，点击管理线路"));
    connect(line_pill_, &QPushButton::clicked, this, [this]() { switch_view("accounts"); });
    h->addWidget(line_pill_);

    ai_pill_ = new QPushButton(bar);
    ai_pill_->setObjectName("pillBtn");
    ai_pill_->setProperty("ai", true);
    ai_pill_->setCursor(Qt::PointingHandCursor);
    ai_pill_->setFocusPolicy(Qt::NoFocus);
    ai_pill_->setToolTip(QCoreApplication::translate("calldesk", "AI 服务按需连接：来电应答时建立，挂断或转接后自动断开"));
    connect(ai_pill_, &QPushButton::clicked, this, [this]() { switch_view("ai"); });
    h->addWidget(ai_pill_);
    return bar;
}

QWidget* MainWindow::build_views() {
    stack_ = new QStackedWidget(this);
    dialer_ = new DialerView(ctrl_, this, stack_);
    call_view_ = new CallView(ctrl_, this, stack_);
    history_ = new HistoryView(ctrl_, this, stack_);
    recordings_ = new RecordingsView(ctrl_, this, stack_);
    contacts_ = new ContactsView(ctrl_, this, stack_);
    accounts_ = new AccountsView(ctrl_, this, stack_);
    ai_view_ = new AiView(ctrl_, this, stack_);
    settings_view_ = new SettingsView(ctrl_, this, stack_);
    stack_->addWidget(dialer_);
    stack_->addWidget(call_view_);
    stack_->addWidget(history_);
    stack_->addWidget(recordings_);
    stack_->addWidget(contacts_);
    stack_->addWidget(accounts_);
    stack_->addWidget(ai_view_);
    stack_->addWidget(settings_view_);
    return stack_;
}

void MainWindow::switch_view(const QString& view_id) {
    if (!stack_ || !meta_for(view_id)) return;
    const bool exists = std::any_of(std::begin(kViews), std::end(kViews),
                                    [&](const ViewMeta& m) { return view_id == QLatin1String(m.id); });
    if (!exists) return;
    QWidget* target = nullptr;
    if (view_id == "dialer") target = dialer_;
    else if (view_id == "call") target = call_view_;
    else if (view_id == "history") target = history_;
    else if (view_id == "recordings") target = recordings_;
    else if (view_id == "contacts") target = contacts_;
    else if (view_id == "accounts") target = accounts_;
    else if (view_id == "ai") target = ai_view_;
    else if (view_id == "settings") target = settings_view_;
    if (!target) return;

    if (view_id != current_view_) {
        if (drawer_ && drawer_->is_open()) drawer_->close_drawer();
        if (transfer_ && transfer_->isVisible()) transfer_->hide();
        if (backdrop_) backdrop_->hide();
    }
    current_view_ = view_id;
    stack_->setCurrentWidget(target);
    for (auto& pr : nav_map_) {
        QPushButton* b = pr.second;
        const bool active = pr.first == view_id;
        if (b->property("active").toBool() != active) set_prop(b, "active", active);
    }
    const ViewMeta* m = meta_for(view_id);
    page_title_->setText(QCoreApplication::translate("calldesk", m->title));
    page_sub_->setText(QCoreApplication::translate("calldesk", m->sub));
    if (incoming_ && incoming_->isVisible()) incoming_->raise();
    if (toast_ && toast_->isVisible()) toast_->raise();
    refresh_current_view();
}

void MainWindow::refresh_current_view() {
    if (!stack_) return;
    QWidget* w = stack_->currentWidget();
    if (w == dialer_) dialer_->refresh();
    else if (w == call_view_) call_view_->refresh();
    else if (w == history_) history_->refresh();
    else if (w == recordings_) recordings_->refresh();
    else if (w == contacts_) contacts_->refresh();
    else if (w == accounts_) accounts_->refresh();
    else if (w == ai_view_) ai_view_->refresh();
    else if (w == settings_view_) settings_view_->refresh();
}

void MainWindow::refresh_shell() {
    if (!ctrl_) return;
    const CallSnapshot snap = ctrl_->calls().snapshot();

    // 线路 pill
    std::string acc_id = ctrl_->accounts().default_outbound_id();
    sip::Account acc;
    bool has_acc = false;
    if (!acc_id.empty() && ctrl_->accounts().get(acc_id, acc)) has_acc = true;
    if (!has_acc) {
        for (const auto& a : ctrl_->accounts().list_all()) {
            if (a.enabled) {
                acc = a;
                has_acc = true;
                break;
            }
        }
    }
    if (has_acc) {
        const sip::RegRuntime rt = ctrl_->sip().registration(acc.id);
        QString state = QCoreApplication::translate("calldesk", "未注册");
        if (rt.state == sip::RegState::Registered) state = QCoreApplication::translate("calldesk", "已注册");
        else if (rt.state == sip::RegState::Registering) state = QCoreApplication::translate("calldesk", "注册中");
        else if (rt.state == sip::RegState::Failed || rt.state == sip::RegState::Expired) state = QCoreApplication::translate("calldesk", "注册失败");
        else if (rt.state == sip::RegState::Disabled) state = QCoreApplication::translate("calldesk", "未启用");
        line_pill_->setText(QCoreApplication::translate("calldesk", "● 线路 · %1").arg(qs(acc.name.empty() ? acc.username : acc.name)));
        line_pill_->setToolTip(QCoreApplication::translate("calldesk", "默认外呼线路：%1（%2）").arg(qs(acc.name), state));
    } else {
        line_pill_->setText(QCoreApplication::translate("calldesk", "● 线路 · 未配置"));
        line_pill_->setToolTip(QCoreApplication::translate("calldesk", "尚未配置任何线路"));
    }

    // AI pill
    QString ai_text;
    bool ai_on = false;
    bool ai_configured = ctrl_->ai().config_valid(nullptr);
    if (ctrl_->ai_test_running()) {
        ai_text = QCoreApplication::translate("calldesk", "● AI 测试中…");
        ai_on = true;
    } else if (snap.active && snap.ai_active) {
        ai_text = QCoreApplication::translate("calldesk", "● AI 接管中 · 通话中");
        ai_on = true;
    } else if (snap.active && snap.ws_connected) {
        ai_text = QCoreApplication::translate("calldesk", "● AI 转写中 · 人工接管");
        ai_on = true;
    } else if (snap.active) {
        ai_text = QCoreApplication::translate("calldesk", "● AI 未连接 · 人工通话中");
    } else if (!ai_configured) {
        ai_text = QCoreApplication::translate("calldesk", "● AI 未配置 · 按需连接");
    } else {
        ai_text = QCoreApplication::translate("calldesk", "● AI 空闲 · 按需连接");
    }
    if (ai_pill_->text() != ai_text) ai_pill_->setText(ai_text);
    if (ai_pill_->property("ai").toBool() != ai_on) set_prop(ai_pill_, "ai", ai_on);

    // 坐席信息（侧栏底部）：依据默认外呼账号显示坐席名与分机号
    if (me_name_ && me_role_) {
        if (has_acc) {
            const QString disp = qs(acc.display.empty() ? (acc.name.empty() ? acc.username : acc.name) : acc.display);
            const QString ext = qs(acc.username);
            if (me_name_->text() != disp) me_name_->setText(disp);
            const QString role = QCoreApplication::translate("calldesk", "坐席 · %1").arg(ext);
            if (me_role_->text() != role) me_role_->setText(role);
            if (me_avatar_) me_avatar_->set_text(disp);
        } else {
            const QString empty_name = QCoreApplication::translate("calldesk", "未配置线路");
            if (me_name_->text() != empty_name) me_name_->setText(empty_name);
            const QString empty_role = QCoreApplication::translate("calldesk", "坐席 · —");
            if (me_role_->text() != empty_role) me_role_->setText(empty_role);
            if (me_avatar_) me_avatar_->set_text(QCoreApplication::translate("calldesk", "座"));
        }
    }

    // 坐席状态
    if (snap.active) {
        me_state_->setText(QCoreApplication::translate("calldesk", "● 通话中"));
        me_state_->setStyleSheet("color:#FFC46B; font-size:11px; font-weight:500; background:transparent;");
    } else {
        me_state_->setText(QCoreApplication::translate("calldesk", "● 空闲"));
        me_state_->setStyleSheet("color:#5EE39A; font-size:11px; font-weight:500; background:transparent;");
    }

    // 侧栏导航徽标
    if (nav_call_) {
        const QString t = snap.active ? QCoreApplication::translate("calldesk", "通话中  ●") : QCoreApplication::translate("calldesk", "通话中");
        if (nav_call_->text() != t) nav_call_->setText(t);
        const bool live = snap.active;
        if (nav_call_->property("live").toBool() != live) set_prop(nav_call_, "live", live);
    }
    if (nav_ai_) {
        QString suffix = QCoreApplication::translate("calldesk", "按需");
        bool live = false;
        if (ctrl_->ai_test_running()) {
            suffix = QCoreApplication::translate("calldesk", "测试中");
            live = true;
        } else if (snap.active && snap.ai_active) {
            suffix = QCoreApplication::translate("calldesk", "通话中");
            live = true;
        } else if (snap.active && snap.ws_connected) {
            suffix = QCoreApplication::translate("calldesk", "转写中");
            live = true;
        } else if (!ai_configured) {
            suffix = QCoreApplication::translate("calldesk", "未配置");
        }
        const QString t = QCoreApplication::translate("calldesk", "AI 接入  · %1").arg(suffix);
        if (nav_ai_->text() != t) nav_ai_->setText(t);
        if (nav_ai_->property("live").toBool() != live) set_prop(nav_ai_, "live", live);
    }
}

void MainWindow::layout_overlays() {
    QWidget* root = centralWidget();
    if (!root) return;
    const QSize s = root->size();
    if (backdrop_) backdrop_->setGeometry(0, 0, s.width(), s.height());
    if (transfer_) {
        transfer_->setGeometry(0, 0, s.width(), s.height());
        if (transfer_->layout()) transfer_->layout()->activate();
    }
    if (drawer_) {
        const int w = qMin(480, s.width() - 120);
        drawer_->setGeometry(s.width() - w, 0, w, s.height());
    }
    if (incoming_) {
        if (incoming_->isVisible()) {
            incoming_->adjustSize();
            const int w = 430;
            const int h = incoming_->sizeHint().height();
            incoming_->setGeometry(s.width() - w - 26, theme::kTopbarHeight + 18, w, qMax(196, h));
        }
    }
    if (toast_) {
        toast_->adjustSize();
        const int x = (s.width() - toast_->width()) / 2;
        const int y = qMax(0, s.height() - toast_->height() - 26);
        toast_->move(x, y);
    }
}

void MainWindow::set_backdrop_visible(bool on) {
    if (!backdrop_) return;
    if (on) {
        backdrop_->setGeometry(0, 0, centralWidget()->width(), centralWidget()->height());
        backdrop_->show();
        backdrop_->raise();
        if (transfer_ && transfer_->isVisible()) transfer_->raise();
        if (drawer_ && drawer_->isVisible()) drawer_->raise();
    } else {
        backdrop_->hide();
    }
}

void MainWindow::on_drawer_changed() {
    const bool open = drawer_ && drawer_->is_open();
    set_backdrop_visible(open || (transfer_ && transfer_->isVisible()));
    if (drawer_) drawer_->raise();
    if (toast_ && toast_->isVisible()) toast_->raise();
}

void MainWindow::on_tick() {
    if (!ctrl_) return;
    ctrl_->tick();

    if (dirty_) {
        dirty_ = false;
        refresh_shell();
        refresh_current_view();
        if (drawer_ && drawer_->is_open()) drawer_->refresh();
        if (incoming_) incoming_->refresh();
        layout_overlays();
    } else if (++refresh_divider_ >= 5) {
        refresh_divider_ = 0;
        refresh_shell();
        refresh_current_view();
    }

    if (incoming_) {
        incoming_->refresh();
        if (incoming_->isVisible()) layout_overlays();
    }
    if (transfer_ && transfer_->isVisible()) transfer_->refresh();
    if (backdrop_ && backdrop_->isVisible() && !(drawer_ && drawer_->is_open()) &&
        !(transfer_ && transfer_->isVisible())) {
        backdrop_->hide();
    }
    if (toast_ && toast_->isVisible()) {
        const int x = (centralWidget()->width() - toast_->width()) / 2;
        const int y = centralWidget()->height() - toast_->height() - 26;
        toast_->move(x, qMax(0, y));
    }
}

void MainWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    layout_overlays();
}

void MainWindow::closeEvent(QCloseEvent* e) {
    // 最小化到托盘：未确认退出且设置开启时，隐藏窗口而非退出
    const bool to_tray = ctrl_ && ctrl_->settings().get_bool("general.minimize_to_tray", true);
    if (to_tray && !quit_confirmed_ && tray_ && QSystemTrayIcon::isSystemTrayAvailable()) {
        hide();
        e->ignore();
        show_tray_message(QCoreApplication::translate("calldesk", "CallDesk AI 仍在运行"),
                          QCoreApplication::translate("calldesk", "已最小化到系统托盘，点击托盘图标恢复窗口。"));
        return;
    }
    if (ctrl_) ctrl_->shutdown();
    e->accept();
    QMainWindow::closeEvent(e);
}

void MainWindow::setup_tray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    // 程序化图标：蓝色圆角方块 + 白色 "C"
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(QColor(0x25, 0x63, 0xEB));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(QRectF(4, 4, 56, 56), 14, 14);
        p.setPen(Qt::white);
        QFont f = p.font();
        f.setPixelSize(34);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRect(4, 4, 56, 56), Qt::AlignCenter, QStringLiteral("C"));
    }
    tray_ = new QSystemTrayIcon(QIcon(pm), this);
    tray_->setToolTip(QStringLiteral("CallDesk AI"));

    auto* menu = new QMenu(this);
    QAction* act_show = menu->addAction(QCoreApplication::translate("calldesk", "显示主窗口"));
    QAction* act_quit = menu->addAction(QCoreApplication::translate("calldesk", "退出"));
    tray_->setContextMenu(menu);

    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) raise_from_tray();
    });
    connect(act_show, &QAction::triggered, this, [this]() { raise_from_tray(); });
    connect(act_quit, &QAction::triggered, this, [this]() { quit_for_real(); });

    tray_->show();
}

void MainWindow::raise_from_tray() {
    showNormal();
    raise();
    activateWindow();
}

void MainWindow::quit_for_real() {
    quit_confirmed_ = true;
    if (ctrl_) ctrl_->shutdown();
    QApplication::quit();
}

void MainWindow::show_tray_message(const QString& title, const QString& body) {
    if (!tray_ || !QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_->showMessage(title, body, QSystemTrayIcon::Information, 4000);
}

// ---------------- Listener ----------------

void MainWindow::on_toast(const std::string& text, bool is_error) { toast(qs(text), is_error); }

void MainWindow::on_changed() { dirty_ = true; }

void MainWindow::on_transcript_ready(const std::string& call_record_id) {
    (void)call_record_id;
    if (!ctrl_ || !ctrl_->settings().get_bool("notify.transcript_done", true)) return;
    show_tray_message(QCoreApplication::translate("calldesk", "转写完成"),
                      QCoreApplication::translate("calldesk", "通话转写与 AI 摘要已生成，可前往「录音与转写」查看。"));
}

void MainWindow::on_incoming(const CallSnapshot& snapshot) {
    if (!incoming_) return;
    const bool popup = ctrl_->settings().get_bool("notify.incoming_popup", true);
    if (popup) {
        incoming_->refresh();
        layout_overlays();
        if (incoming_->isVisible()) {
            incoming_->raise();
            if (toast_ && toast_->isVisible()) toast_->raise();
        }
    }
    // 桌面通知（托盘气泡）：弹屏关闭或窗口不可见时补充提示
    if (!isVisible() || !popup) {
        const QString who = snapshot.contact_name.empty() ? qs(format_dial_display(snapshot.number))
                                                          : qs(snapshot.contact_name);
        show_tray_message(QCoreApplication::translate("calldesk", "来电"), who);
    }
}

// ---------------- UiHost ----------------

void MainWindow::toast(const QString& text, bool error) {
    if (!toast_) return;
    toast_->setProperty("error", error);
    repolish(toast_);
    toast_->show_message(text, error ? 3400 : 2600);
    layout_overlays();
    toast_->raise();
}

void MainWindow::navigate(const QString& view) {
    if (view == "call" && !ctrl_->calls().has_active_call()) {
        // 通话页无活动通话时仍可进入，显示空状态
    }
    switch_view(view);
}

void MainWindow::dial_number(const QString& number, const QString& account_id) {
    if (!ctrl_) return;
    std::string acc = ss(account_id);
    if (acc.empty()) acc = ctrl_->accounts().default_outbound_id();
    if (acc.empty()) {
        for (const auto& a : ctrl_->accounts().list_all()) {
            if (a.enabled) {
                acc = a.id;
                break;
            }
        }
    }
    if (acc.empty()) {
        toast(QCoreApplication::translate("calldesk", "没有可用的外呼线路，请先在「账号与线路」启用线路"), true);
        return;
    }
    std::string err;
    if (ctrl_->dial(acc, ss(number), &err)) {
        switch_view("call");
    }
}

void MainWindow::open_record_drawer(const QString& record_id) {
    if (!drawer_) return;
    drawer_->open_record(record_id);
    if (drawer_->is_open()) {
        layout_overlays();
        drawer_->raise();
        set_backdrop_visible(true);
        drawer_->raise();
    }
}

void MainWindow::show_transfer_layer() {
    if (!ctrl_->calls().has_active_call()) {
        toast(QCoreApplication::translate("calldesk", "当前没有进行中的通话"), true);
        return;
    }
    if (!transfer_) return;
    set_backdrop_visible(true);
    transfer_->open();
    transfer_->raise();
}

void MainWindow::show_about() {
    QMessageBox box(this);
    box.setWindowTitle(QCoreApplication::translate("calldesk", "关于 CallDesk AI"));
    box.setTextFormat(Qt::PlainText);
    box.setText(qs(about_notice_text()));
    box.setIcon(QMessageBox::Information);
    box.exec();
}

void MainWindow::open_path(const QString& path) {
    if (path.isEmpty()) return;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        toast(QCoreApplication::translate("calldesk", "无法打开路径：%1").arg(path), true);
}

void MainWindow::refresh_all() {
    if (!ctrl_) return;
    dirty_ = true;
    refresh_shell();
    refresh_current_view();
    if (drawer_ && drawer_->is_open()) drawer_->refresh();
    if (incoming_) incoming_->refresh();
}

}  // namespace calldesk::ui
