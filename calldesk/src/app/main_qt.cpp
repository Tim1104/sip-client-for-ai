// SPDX-License-Identifier: GPL-3.0-or-later
// 应用入口（M0 壳）：单实例（QLocalServer）、SQLite 设置加载、主窗口。
// 需要 Qt 6；未安装 Qt 时 CMake 跳过本目标（core + 测试仍可构建）。
#include <QApplication>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMessageBox>
#include <QStandardPaths>

#include "app/i18n.h"
#include "storage/database.h"
#include "storage/settings.h"
#include "ui/main_window_qt.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("CallDesk AI");
    QApplication::setOrganizationName("CallDesk");

    const QString data_dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(data_dir);
    const QString lock_path = data_dir + "/calldesk.lock";
    QLockFile lock(lock_path);
    if (!lock.tryLock(100)) {
        // 已有实例：通知其前置窗口（单实例，PRD 9.2）
        QLocalSocket socket;
        socket.connectToServer("calldesk-single-instance");
        if (socket.waitForConnected(300)) {
            socket.write("activate");
            socket.flush();
            socket.waitForBytesWritten(300);
        }
        return 0;
    }

    calldesk::Database db;
    std::string err;
    if (!db.open((data_dir + "/calldesk.db").toStdString(), &err)) {
        QMessageBox::critical(nullptr, "CallDesk AI",
                              QString("无法打开本地数据库：%1").arg(QString::fromStdString(err)));
        return 1;
    }
    if (!db.migrate(&err)) {
        QMessageBox::critical(nullptr, "CallDesk AI",
                              QString("数据库迁移失败：%1").arg(QString::fromStdString(err)));
        return 1;
    }
    calldesk::SettingsStore settings(db);
    settings.load();
    calldesk::i18n::set_language(settings.get_string("general.language", "zh-CN"));

    calldesk::MainWindow window(&settings);

    QLocalServer server;
    QLocalServer::removeServer("calldesk-single-instance");
    server.listen("calldesk-single-instance");
    QObject::connect(&server, &QLocalServer::newConnection, &window, [&server, &window]() {
        QLocalSocket* conn = server.nextPendingConnection();
        if (conn) {
            conn->waitForReadyRead(200);
            window.showNormal();
            window.raise();
            window.activateWindow();
            conn->deleteLater();
        }
    });

    window.show();
    return app.exec();
}
