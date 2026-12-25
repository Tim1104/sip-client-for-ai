// SPDX-License-Identifier: GPL-3.0-or-later
// Qt 6 Widgets 主窗口壳（M0）：侧栏 216px + 顶栏 62px + 内容区；8 个视图空壳可切换；
// 控件 objectName 沿用原型 DOM id（PRD 附录 B）；浅色主题 tokens 来自 app/theme.h。
// 注意：本文件需要 Qt 6 才能编译（本机未安装 Qt 时由 CMake 自动跳过）。
#pragma once

#include <QLabel>
#include <QMainWindow>
#include <QStackedWidget>
#include <QWidget>

class QListWidget;
class QPushButton;
class QFrame;

namespace calldesk {

class SettingsStore;

class Toast : public QWidget {
    Q_OBJECT
public:
    explicit Toast(QWidget* parent = nullptr);
    void show_message(const QString& text, int duration_ms = 2600);

private:
    QLabel* label_ = nullptr;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(SettingsStore* settings, QWidget* parent = nullptr);
    void switch_view(const QString& view_id);
    void show_toast(const QString& text);

private slots:
    void on_nav_changed(int row);
    void on_about_clicked();

private:
    QWidget* build_sidebar();
    QWidget* build_topbar();
    QStackedWidget* build_views();
    void apply_theme();

    SettingsStore* settings_ = nullptr;
    QListWidget* nav_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QLabel* page_title_ = nullptr;
    QLabel* page_sub_ = nullptr;
    QLabel* ai_top_label_ = nullptr;
    QLabel* me_state_ = nullptr;
    Toast* toast_ = nullptr;
    QString current_view_;
};

}  // namespace calldesk
