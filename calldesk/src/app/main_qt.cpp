// SPDX-License-Identifier: GPL-3.0-or-later
// 应用入口：单实例（QLockFile + QLocalServer）、装配 AppController（SQLite / 设置 / SIP Mock / AI / 录音 /
// 转写 / 邮件 / 遥测 / 更新 / 诊断）、加载全局主题并显示主窗口（8 视图 + 3 浮层 + Toast）。
// 需要 Qt 6；未安装 Qt 时 CMake 跳过本目标（core + 测试仍可构建）。
#include <QApplication>
#include <QDir>
#include <QFont>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVariant>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/app_controller.h"
#include "core/paths.h"
#include "ui/main_window_qt.h"
#include "ui/ui_kit_qt.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("CallDesk AI"));
    QApplication::setOrganizationName(QStringLiteral("CallDesk"));
    QApplication::setApplicationDisplayName(QStringLiteral("CallDesk AI"));
    QApplication::setFont(QFont(QStringLiteral("PingFang SC"), 13));

    // 数据目录：默认走平台约定；可用 CALLDESK_DATA_DIR 指定独立配置目录（便于演示 / 测试）
    std::string data_dir = calldesk::paths::data_dir();
    std::string rec_dir = calldesk::paths::recordings_dir();
    std::string log_dir = calldesk::paths::logs_dir();
    const QString override_dir = qEnvironmentVariable("CALLDESK_DATA_DIR").trimmed();
    if (!override_dir.isEmpty()) {
        data_dir = override_dir.toStdString();
        rec_dir = (QDir(override_dir).filePath(QStringLiteral("recordings"))).toStdString();
        log_dir = (QDir(override_dir).filePath(QStringLiteral("logs"))).toStdString();
        qputenv("CALLDESK_RECORDINGS_DIR", QByteArray::fromStdString(rec_dir));
    }
    QDir().mkpath(QString::fromStdString(data_dir));
    QDir().mkpath(QString::fromStdString(rec_dir));
    QDir().mkpath(QString::fromStdString(log_dir));

    // 单实例（PRD 9.2）：第二个实例通知已运行实例前置窗口后退出
    const QString lock_path = QDir(QString::fromStdString(data_dir)).filePath(QStringLiteral("calldesk.lock"));
    QLockFile lock(lock_path);
    if (!lock.tryLock(100)) {
        QLocalSocket socket;
        socket.connectToServer(QStringLiteral("calldesk-single-instance"));
        if (socket.waitForConnected(300)) {
            socket.write("activate");
            socket.flush();
            socket.waitForBytesWritten(300);
        }
        return 0;
    }

    calldesk::AppPaths paths;
    paths.data_dir = data_dir;
    paths.recordings_dir = rec_dir;
    paths.logs_dir = log_dir;

    calldesk::AppDeps deps;  // 无外部网络时使用离线 HTTP / Mock 邮件 / 脚本化 AI 传输
    const bool demo_seed = qEnvironmentVariable("CALLDESK_DEMO") != QLatin1String("0");
    calldesk::AppController ctrl(paths, std::move(deps), demo_seed);
    std::string init_err;
    if (!ctrl.initialize(&init_err)) {
        QMessageBox::critical(nullptr, QStringLiteral("CallDesk AI"),
                              QStringLiteral("应用初始化失败：%1").arg(QString::fromStdString(init_err)));
        return 1;
    }

    app.setStyleSheet(calldesk::ui::app_stylesheet());

    calldesk::ui::MainWindow window(&ctrl);

    QLocalServer server;
    QLocalServer::removeServer(QStringLiteral("calldesk-single-instance"));
    server.listen(QStringLiteral("calldesk-single-instance"));
    QObject::connect(&server, &QLocalServer::newConnection, &window, [&server, &window]() {
        while (QLocalSocket* conn = server.nextPendingConnection()) {
            conn->waitForReadyRead(200);
            window.showNormal();
            window.raise();
            window.activateWindow();
            conn->deleteLater();
        }
    });

    window.show();

    // 开发/验收辅助：CALLDESK_SHOT_DIR 指定目录时自动遍历 8 视图与浮层并截图后退出。
    const QString shot_dir = qEnvironmentVariable("CALLDESK_SHOT_DIR").trimmed();
    if (!shot_dir.isEmpty()) {
        QDir().mkpath(shot_dir);
        window.resize(1380, 848);
        struct Step {
            int delay_ms;
            std::function<void()> fn;
        };
        auto steps = std::make_shared<std::vector<Step>>();
        auto shot = [&window, shot_dir](const QString& name) {
            window.grab().save(QDir(shot_dir).filePath(name + QStringLiteral(".png")));
        };
        auto send_escape = [&window]() {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(&window, &press);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(&window, &release);
        };

        steps->push_back({700, [&window, shot]() { window.switch_view("dialer"); shot("01_dialer"); }});
        steps->push_back({600, [&window, shot]() { window.dial_number("13800138000"); }});
        steps->push_back({900, [shot]() { shot("02_call"); }});
        steps->push_back({300, [&window]() { window.show_transfer_layer(); }});
        steps->push_back({500, [shot, send_escape]() { shot("03_transfer"); send_escape(); }});
        steps->push_back({500, [&ctrl, &window, shot]() {
            ctrl.hangup();
            window.switch_view("history");
            shot("04_history");
        }});
        steps->push_back({500, [&ctrl, &window, shot]() {
            const auto recs = ctrl.records().recent(1);
            if (!recs.empty()) window.open_record_drawer(QString::fromStdString(recs.front().id));
            shot("05_record_drawer");
        }});
        steps->push_back({400, [send_escape, &window, shot]() {
            send_escape();
            window.switch_view("recordings");
            shot("06_recordings");
        }});
        auto scroll_visible = [&window](int value) {
            for (QScrollArea* sa : window.findChildren<QScrollArea*>()) {
                if (!sa->isVisible()) continue;
                QScrollBar* sb = sa->verticalScrollBar();
                if (!sb || sb->maximum() <= 0) continue;
                sb->setValue(value < 0 ? sb->maximum() : qMin(value, sb->maximum()));
            }
        };

        steps->push_back({500, [&window, shot]() { window.switch_view("contacts"); shot("07_contacts"); }});
        steps->push_back({500, [&window, shot]() { window.switch_view("accounts"); shot("08_accounts"); }});
        steps->push_back({500, [&window, shot]() { window.switch_view("ai"); shot("09_ai"); }});
        steps->push_back({400, [scroll_visible, shot]() {
            scroll_visible(-1);
            shot("09_ai_bottom");
        }});
        steps->push_back({500, [&window, shot, scroll_visible]() {
            window.switch_view("settings");
            scroll_visible(0);
            shot("10_settings");
        }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(520); shot("10_settings_b"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(1040); shot("10_settings_c"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(1560); shot("10_settings_d"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(-1); shot("10_settings_e"); }});
        steps->push_back({600, [&ctrl, &window, shot]() {
            window.switch_view("dialer");
            ctrl.simulate_incoming("13800138000");
        }});
        steps->push_back({900, [&ctrl, shot]() {
            shot("11_incoming");
            ctrl.reject_incoming();
        }});
        steps->push_back({400, [&app]() { app.quit(); }});

        auto index = std::make_shared<size_t>(0);
        auto runner = std::make_shared<std::function<void()>>();
        *runner = [steps, index, runner, &app]() {
            if (*index >= steps->size()) {
                app.quit();
                return;
            }
            const Step step = (*steps)[(*index)++];
            QTimer::singleShot(step.delay_ms, &app, [step, runner]() {
                if (step.fn) step.fn();
                (*runner)();
            });
        };
        QTimer::singleShot(300, &app, [runner]() { (*runner)(); });
    }

    const int rc = app.exec();
    ctrl.shutdown();
    return rc;
}
