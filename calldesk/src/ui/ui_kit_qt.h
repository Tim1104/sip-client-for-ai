// SPDX-License-Identifier: GPL-3.0-or-later
// Qt Widgets UI 工具集：设计 tokens 访问、控件工厂（卡片/按钮/chip/开关/标签）、全局 QSS。
// 仅 Qt 构建使用（文件名以 _qt 结尾，不进入核心库与零依赖单测）。
#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QWidget>

namespace calldesk::ui {

// 设计 token 颜色（PRD 5.1，与 app/theme.h 值一致）
QColor col(const char* token);
QString css(const char* token);

// 控件工厂
QLabel* label(const QString& text, int px = 13, int weight = 400, const char* color = "#16233A",
              QWidget* parent = nullptr);
QFrame* card(QWidget* parent = nullptr);
QFrame* hline(QWidget* parent = nullptr);
QLabel* chip(const QString& text, const char* kind, QWidget* parent = nullptr);  // green/amber/red/blue/purple/teal/gray/outline
QPushButton* btn(const QString& text, const char* kind = "primary", QWidget* parent = nullptr);
QPushButton* icon_btn(const QString& glyph, const QString& tooltip, QWidget* parent = nullptr);
// 设置标题 + 说明（左右布局由调用方组装）
QWidget* title_block(const QString& title, const QString& desc, QWidget* parent = nullptr);

// 开关（PRD 5.2）：36×20 圆角，checked 蓝色（ai=true 紫色）
class Switch : public QAbstractButton {
public:
    explicit Switch(QWidget* parent = nullptr);
    void set_ai(bool purple) {
        ai_ = purple;
        update();
    }
    void set_checked_silent(bool on) {
        if (isChecked() != on) {
            blockSignals(true);
            setChecked(on);
            blockSignals(false);
            update();
        }
    }
    QSize sizeHint() const override { return QSize(36, 20); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& pos) const override;

private:
    bool ai_ = false;
};

// 头像圆（文字首字）
class Avatar : public QWidget {
public:
    Avatar(const QString& text, int size = 34, QWidget* parent = nullptr);
    void set_text(const QString& t) {
        text_ = t.left(1);
        update();
    }
    void set_colors(const QColor& bg, const QColor& fg) {
        bg_ = bg;
        fg_ = fg;
        update();
    }
    QSize sizeHint() const override { return QSize(size_, size_); }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString text_;
    int size_;
    QColor bg_{0xE8, 0xEE, 0xFA};
    QColor fg_{0x2E, 0x5A, 0xAC};
};

// 应用全局样式表（基于 tokens 生成）
QString app_stylesheet();

// 公共快捷键映射（QSS 颜色打包）
QString chip_style(const char* kind);

// 去掉富文本转义
QString esc(const QString& s);

}  // namespace calldesk::ui
