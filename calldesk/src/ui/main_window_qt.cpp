// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/main_window_qt.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "app/about_info.h"
#include "app/i18n.h"
#include "app/theme.h"
#include "storage/settings.h"

namespace calldesk {

Toast::Toast(QWidget* parent) : QWidget(parent) {
    setObjectName("toast");
    setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 10, 16, 10);
    label_ = new QLabel(this);
    label_->setObjectName("toastText");
    label_->setStyleSheet("color: #FFFFFF; font-size: 13px;");
    layout->addWidget(label_);
    setStyleSheet("QWidget#toast { background: #0E1A2B; border-radius: 10px; }");
    hide();
}

void Toast::show_message(const QString& text, int duration_ms) {
    label_->setText(text);
    adjustSize();
    if (parentWidget()) {
        move((parentWidget()->width() - width()) / 2, parentWidget()->height() - height() - 32);
    }
    show();
    raise();
    QTimer::singleShot(duration_ms, this, [this]() { hide(); });
}

MainWindow::MainWindow(SettingsStore* settings, QWidget* parent)
    : QMainWindow(parent), settings_(settings) {
    setWindowTitle(QString::fromStdString(i18n::tr("app.name")));
    setMinimumSize(theme::kWindowMinWidth, theme::kWindowMinHeight);
    resize(theme::kWindowBaseWidth, theme::kWindowBaseHeight);

    auto* central = new QWidget(this);
    auto* root = new QHBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(build_sidebar());

    auto* right = new QWidget(central);
    auto* right_layout = new QVBoxLayout(right);
    right_layout->setContentsMargins(0, 0, 0, 0);
    right_layout->setSpacing(0);
    right_layout->addWidget(build_topbar());
    stack_ = build_views();
    right_layout->addWidget(stack_, 1);
    root->addWidget(right, 1);

    setCentralWidget(central);
    toast_ = new Toast(central);
    apply_theme();
    switch_view("dialer");
}

QWidget* MainWindow::build_sidebar() {
    auto* side = new QFrame(this);
    side->setObjectName("sidebar");
    side->setFixedWidth(theme::kSidebarWidth);
    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(14, 18, 14, 14);
    layout->setSpacing(8);

    auto* brand = new QLabel("CallDesk", side);
    brand->setStyleSheet("color: #FFFFFF; font-size: 18px; font-weight: 700;");
    layout->addWidget(brand);
    auto* sub = new QLabel(QString::fromStdString(i18n::tr("app.subtitle")), side);
    sub->setStyleSheet("color: #8B99AD; font-size: 11px;");
    layout->addWidget(sub);

    auto add_section = [&](const char* key) {
        auto* label = new QLabel(QString::fromStdString(i18n::tr(key)), side);
        label->setStyleSheet("color: #8B99AD; font-size: 10.5px; margin-top: 10px;");
        layout->addWidget(label);
    };
    add_section("nav.section.workbench");

    nav_ = new QListWidget(side);
    nav_->setObjectName("navList");
    nav_->setFrameShape(QFrame::NoFrame);
    nav_->setStyleSheet(
        "QListWidget { background: transparent; color: #C7D2E3; border: none; outline: none; }"
        "QListWidget::item { padding: 8px 10px; border-radius: 10px; }"
        "QListWidget::item:selected { background: #1D4FD7; color: #FFFFFF; }");
    const struct {
        const char* view;
        const char* key;
    } kWorkbench[] = {{"dialer", "nav.dialer"},
                      {"call", "nav.call"},
                      {"history", "nav.history"},
                      {"recordings", "nav.recordings"},
                      {"contacts", "nav.contacts"}};
    for (const auto& item : kWorkbench) {
        auto* row = new QListWidgetItem(QString::fromStdString(i18n::tr(item.key)), nav_);
        row->setData(Qt::UserRole, QString(item.view));
    }
    layout->addWidget(nav_);
    add_section("nav.section.manage");
    auto* manage = new QListWidget(side);
    manage->setObjectName("navManageList");
    manage->setFrameShape(QFrame::NoFrame);
    manage->setStyleSheet(nav_->styleSheet());
    const struct {
        const char* view;
        const char* key;
    } kManage[] = {
        {"accounts", "nav.accounts"}, {"ai", "nav.ai"}, {"settings", "nav.settings"}};
    for (const auto& item : kManage) {
        auto* row = new QListWidgetItem(QString::fromStdString(i18n::tr(item.key)), manage);
        row->setData(Qt::UserRole, QString(item.view));
    }
    manage->setFixedHeight(3 * 38 + 8);
    layout->addWidget(manage);
    layout->addStretch(1);

    auto* me = new QLabel("林晓雨 · 坐席 8001", side);
    me->setStyleSheet("color: #C7D2E3; font-size: 12px;");
    layout->addWidget(me);
    me_state_ = new QLabel(QString::fromStdString(i18n::tr("state.idle")), side);
    me_state_->setObjectName("meState");
    me_state_->setStyleSheet("color: #12A150; font-size: 11px;");
    layout->addWidget(me_state_);

    auto* about_btn = new QPushButton(QString::fromUtf8("关于 CallDesk AI"), side);
    about_btn->setObjectName("btnAbout");
    about_btn->setFlat(true);
    about_btn->setStyleSheet("color: #8B99AD; text-align: left; border: none;");
    layout->addWidget(about_btn);
    connect(about_btn, &QPushButton::clicked, this, [this]() { on_about_clicked(); });

    connect(nav_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) return;
        auto* item = nav_->item(row);
        if (item) switch_view(item->data(Qt::UserRole).toString());
    });
    connect(manage, &QListWidget::currentRowChanged, this, [this, manage](int row) {
        if (row < 0) return;
        auto* item = manage->item(row);
        if (item) switch_view(item->data(Qt::UserRole).toString());
    });
    return side;
}

QWidget* MainWindow::build_topbar() {
    auto* top = new QFrame(this);
    top->setObjectName("topbar");
    top->setFixedHeight(theme::kTopbarHeight);
    auto* layout = new QHBoxLayout(top);
    layout->setContentsMargins(24, 8, 24, 8);
    auto* titles = new QVBoxLayout();
    titles->setSpacing(0);
    page_title_ = new QLabel(top);
    page_title_->setObjectName("pageTitle");
    page_title_->setStyleSheet("font-size: 16.5px; font-weight: 600; color: #16233A;");
    page_sub_ = new QLabel(top);
    page_sub_->setObjectName("pageSub");
    page_sub_->setStyleSheet("font-size: 11.5px; color: #8B99AD;");
    titles->addWidget(page_title_);
    titles->addWidget(page_sub_);
    layout->addLayout(titles);
    layout->addStretch(1);
    auto* pill = new QFrame(top);
    pill->setObjectName("aiTopPill");
    pill->setStyleSheet("QFrame#aiTopPill { background: #FFFFFF; border: 1px solid #E5EAF2;"
                        " border-radius: 12px; padding: 4px 10px; }");
    auto* pill_layout = new QHBoxLayout(pill);
    pill_layout->setContentsMargins(8, 4, 8, 4);
    ai_top_label_ = new QLabel(QString::fromStdString(i18n::tr("ai.idle")), pill);
    ai_top_label_->setObjectName("aiTopLabel");
    pill_layout->addWidget(ai_top_label_);
    layout->addWidget(pill);
    return top;
}

QStackedWidget* MainWindow::build_views() {
    auto* stack = new QStackedWidget(this);
    stack->setObjectName("viewStack");
    const char* kViews[] = {"dialer", "call", "history", "recordings",
                            "contacts", "accounts", "ai", "settings"};
    for (const char* id : kViews) {
        const auto& meta = i18n::view_meta(id);
        auto* view = new QWidget(stack);
        view->setObjectName(QString("view-") + id);
        view->setStyleSheet("QWidget#view-" + QString(id) + " { background: #F3F6FB; }");
        auto* layout = new QVBoxLayout(view);
        layout->setContentsMargins(24, 18, 24, 30);
        layout->setSpacing(16);
        auto* card = new QFrame(view);
        card->setObjectName("placeholderCard");
        card->setStyleSheet("QFrame#placeholderCard { background: #FFFFFF; border: 1px solid #E5EAF2;"
                            " border-radius: 14px; }");
        auto* card_layout = new QVBoxLayout(card);
        card_layout->setContentsMargins(18, 16, 18, 16);
        auto* title = new QLabel(QString::fromUtf8(meta.title), card);
        title->setStyleSheet("font-size: 13.5px; font-weight: 600; color: #16233A;");
        auto* desc = new QLabel(QString::fromUtf8(meta.sub), card);
        desc->setWordWrap(true);
        desc->setStyleSheet("font-size: 12.5px; color: #5A6B83;");
        card_layout->addWidget(title);
        card_layout->addWidget(desc);
        if (QString(id) == "settings") {
            auto* toggle = new QCheckBox(QString::fromUtf8("关闭主窗口时最小化到托盘"), card);
            toggle->setObjectName("setMinimizeToTray");
            toggle->setChecked(settings_ ? settings_->get_bool("general.minimize_to_tray", true)
                                         : true);
            connect(toggle, &QCheckBox::toggled, this, [this](bool checked) {
                if (!settings_) return;
                settings_->set("general.minimize_to_tray", Json(checked));
                show_toast(QString::fromStdString(i18n::tr("toast.settings_saved")));
            });
            card_layout->addWidget(toggle);
        }
        layout->addWidget(card);
        layout->addStretch(1);
        stack->addWidget(view);
    }
    return stack;
}

void MainWindow::apply_theme() {
    setStyleSheet(
        "QMainWindow { background: #F3F6FB; }"
        "QFrame#sidebar { background: #0E1A2B; }"
        "QFrame#topbar { background: #FFFFFF; border-bottom: 1px solid #E5EAF2; }"
        "QPushButton { background: #2563EB; color: #FFFFFF; border: none; border-radius: 10px;"
        " padding: 7px 14px; font-size: 12.5px; }"
        "QPushButton:hover { background: #1D4FD7; }"
        "QPushButton:disabled { opacity: 0.5; }");
}

void MainWindow::switch_view(const QString& view_id) {
    current_view_ = view_id;
    const auto& meta = i18n::view_meta(view_id.toStdString());
    page_title_->setText(QString::fromUtf8(meta.title));
    page_sub_->setText(QString::fromUtf8(meta.sub));
    auto* view = stack_->findChild<QWidget*>(QString("view-") + view_id);
    if (view) stack_->setCurrentWidget(view);
}

void MainWindow::show_toast(const QString& text) {
    if (toast_) toast_->show_message(text);
}

void MainWindow::on_nav_changed(int row) {
    if (row >= 0 && nav_ && nav_->item(row)) {
        switch_view(nav_->item(row)->data(Qt::UserRole).toString());
    }
}

void MainWindow::on_about_clicked() {
    QMessageBox box(this);
    box.setWindowTitle(QString::fromStdString(i18n::tr("about.title")));
    box.setText(QString::fromStdString(about_notice_text()));
    box.setIcon(QMessageBox::Information);
    box.exec();
}

}  // namespace calldesk
