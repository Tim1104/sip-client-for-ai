// SPDX-License-Identifier: GPL-3.0-or-later
// Qt 6 Widgets 主窗口：侧栏 216px + 顶栏 62px + 内容区（8 视图）+ 浮层（来电弹屏 / 转接弹窗 / 详情抽屉 / Toast）
#pragma once

#include <QMainWindow>
#include <QTimer>
#include <QWidget>

#include "app/app_controller.h"
#include "ui/views_qt.h"

class QLabel;
class QPushButton;
class QStackedWidget;
class QSystemTrayIcon;

namespace calldesk::ui {
class Avatar;

class Toast : public QWidget {
public:
    explicit Toast(QWidget* parent = nullptr);
    void show_message(const QString& text, int duration_ms = 2600);

private:
    QLabel* label_ = nullptr;
    QTimer hide_timer_;
};

class MainWindow : public QMainWindow, public AppController::Listener, public UiHost {
public:
    explicit MainWindow(AppController* ctrl, QWidget* parent = nullptr);
    ~MainWindow() override;

    void switch_view(const QString& view_id);
    void show_toast(const QString& text);
    QString current_view() const { return current_view_; }

    // AppController::Listener
    void on_toast(const std::string& text, bool is_error) override;
    void on_changed() override;
    void on_incoming(const CallSnapshot& snapshot) override;
    void on_transcript_ready(const std::string& call_record_id) override;

    // UiHost
    void toast(const QString& text, bool error = false) override;
    void navigate(const QString& view) override;
    void dial_number(const QString& number, const QString& account_id = QString()) override;
    void open_record_drawer(const QString& record_id) override;
    void show_transfer_layer() override;
    void show_about() override;
    void open_path(const QString& path) override;
    void refresh_all() override;

protected:
    void resizeEvent(QResizeEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    QWidget* build_sidebar();
    QWidget* build_topbar();
    QWidget* build_views();
    void layout_overlays();
    void refresh_shell();
    void refresh_current_view();
    void on_tick();
    void set_backdrop_visible(bool on);
    void on_drawer_changed();
    void setup_tray();
    void quit_for_real();
    void raise_from_tray();
    void show_tray_message(const QString& title, const QString& body);

    AppController* ctrl_ = nullptr;
    QList<QPushButton*> nav_buttons_;
    QList<QPair<QString, QPushButton*>> nav_map_;
    QPushButton* nav_call_ = nullptr;
    QPushButton* nav_ai_ = nullptr;
    QLabel* page_title_ = nullptr;
    QLabel* page_sub_ = nullptr;
    QPushButton* line_pill_ = nullptr;
    QPushButton* ai_pill_ = nullptr;
    QLabel* ai_top_label_ = nullptr;
    QLabel* me_name_ = nullptr;
    QLabel* me_role_ = nullptr;
    QLabel* me_state_ = nullptr;
    Avatar* me_avatar_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    DialerView* dialer_ = nullptr;
    CallView* call_view_ = nullptr;
    HistoryView* history_ = nullptr;
    RecordingsView* recordings_ = nullptr;
    ContactsView* contacts_ = nullptr;
    AccountsView* accounts_ = nullptr;
    AiView* ai_view_ = nullptr;
    SettingsView* settings_view_ = nullptr;
    IncomingPopup* incoming_ = nullptr;
    TransferLayer* transfer_ = nullptr;
    RecordDrawer* drawer_ = nullptr;
    Toast* toast_ = nullptr;
    QWidget* backdrop_ = nullptr;
    QSystemTrayIcon* tray_ = nullptr;
    QTimer timer_;
    QString current_view_;
    int refresh_divider_ = 0;
    bool dirty_ = false;
    bool quit_confirmed_ = false;
};

}  // namespace calldesk::ui
