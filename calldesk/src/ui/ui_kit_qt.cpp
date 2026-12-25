// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ui_kit_qt.h"

#include <QFont>
#include <QHBoxLayout>
#include <QPainter>
#include <QVBoxLayout>

#include "app/theme.h"

namespace calldesk::ui {

QColor col(const char* token) {
    const std::string v = theme::color(token);
    return QColor(QString::fromStdString(v));
}

QString css(const char* token) { return QString::fromStdString(theme::color(token)); }

QString esc(const QString& s) { return s.toHtmlEscaped(); }

QLabel* label(const QString& text, int px, int weight, const char* color, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setStyleSheet(QString("font-size:%1px; font-weight:%2; color:%3; background:transparent;")
                         .arg(px)
                         .arg(weight)
                         .arg(QString::fromUtf8(color)));
    l->setWordWrap(false);
    return l;
}

QFrame* card(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setProperty("card", true);
    f->setAttribute(Qt::WA_StyledBackground, true);
    return f;
}

QFrame* hline(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setFixedHeight(1);
    f->setStyleSheet("background:#E5EAF2; border:none;");
    return f;
}

QString chip_style(const char* kind) {
    const QString k = QString::fromUtf8(kind);
    return k;
}

QLabel* chip(const QString& text, const char* kind, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setProperty("chip", QString::fromUtf8(kind));
    l->setAlignment(Qt::AlignCenter);
    l->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return l;
}

QPushButton* btn(const QString& text, const char* kind, QWidget* parent) {
    auto* b = new QPushButton(text, parent);
    b->setProperty("kind", QString::fromUtf8(kind));
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::StrongFocus);
    return b;
}

QPushButton* icon_btn(const QString& glyph, const QString& tooltip, QWidget* parent) {
    auto* b = new QPushButton(glyph, parent);
    b->setProperty("kind", "icon");
    b->setToolTip(tooltip);
    b->setCursor(Qt::PointingHandCursor);
    b->setFixedSize(32, 32);
    return b;
}

QWidget* title_block(const QString& title, const QString& desc, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* lay = new QVBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(2);
    auto* t = label(title, 12.5 > 0 ? 13 : 13, 500, "#16233A", w);
    lay->addWidget(t);
    if (!desc.isEmpty()) {
        auto* d = label(desc, 11, 400, "#8B99AD", w);
        d->setWordWrap(true);
        lay->addWidget(d);
    }
    return w;
}

// ---------------- Switch ----------------

Switch::Switch(QWidget* parent) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedSize(36, 20);
}

bool Switch::hitButton(const QPoint& pos) const { return rect().contains(pos); }

void Switch::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track(0.5, 0.5, width() - 1.0, height() - 1.0);
    QColor bg(0xCB, 0xD5, 0xE1);
    if (isChecked()) bg = ai_ ? QColor(0x6D, 0x4A, 0xFF) : QColor(0x25, 0x63, 0xEB);
    if (!isEnabled()) bg.setAlpha(110);
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const qreal d = height() - 4.0;
    const qreal x = isChecked() ? width() - d - 2.0 : 2.0;
    p.setBrush(QColor(255, 255, 255));
    p.setPen(QPen(QColor(15, 27, 45, 60), 0.8));
    p.drawEllipse(QRectF(x, 2.0, d, d));
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(37, 99, 235, 110), 1.5));
        p.drawRoundedRect(track.adjusted(-1.5, -1.5, 1.5, 1.5), 12, 12);
    }
}

// ---------------- Avatar ----------------

Avatar::Avatar(const QString& text, int size, QWidget* parent)
    : QWidget(parent), text_(text.left(1)), size_(size) {
    setFixedSize(size, size);
}

void Avatar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(bg_);
    p.drawEllipse(rect().adjusted(0, 0, -1, -1));
    p.setPen(fg_);
    QFont f = font();
    f.setPixelSize(static_cast<int>(size_ * 0.4));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.drawText(rect(), Qt::AlignCenter, text_);
}

// ---------------- 全局样式表 ----------------

QString app_stylesheet() {
    return QString(R"QSS(
* { outline: none; }
QWidget { color: #16233A; font-size: 13px; font-family: "PingFang SC", "Microsoft YaHei", "Noto Sans CJK SC", "Segoe UI", sans-serif; }
QMainWindow, QWidget#appRoot { background: #F3F6FB; }
QFrame#sidebar { background: #0E1A2B; border: none; }
QFrame#topbar { background: #FFFFFF; border: none; border-bottom: 1px solid #E5EAF2; }
QFrame[card="true"] { background: #FFFFFF; border: 1px solid #E5EAF2; border-radius: 14px; }
QFrame[flat="true"] { background: transparent; border: none; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { width: 9px; background: transparent; margin: 2px; }
QScrollBar::handle:vertical { background: #CFD8E5; border-radius: 4px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #B4C2D6; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal { height: 9px; background: transparent; margin: 2px; }
QScrollBar::handle:horizontal { background: #CFD8E5; border-radius: 4px; min-width: 28px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }

QLabel[chip="green"]  { background: #E7F7EE; color: #0B7F3D; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="amber"]  { background: #FFF4DF; color: #9A5B00; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="red"]    { background: #FDEBEC; color: #C62828; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="blue"]   { background: #EAF1FF; color: #1F53C9; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="purple"] { background: #F0ECFF; color: #5338D6; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="teal"]   { background: #E4F6F4; color: #0A7568; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="gray"]   { background: #F0F3F8; color: #66788F; border-radius: 10px; padding: 2px 8px; font-size: 10.5px; font-weight: 500; }
QLabel[chip="outline"]{ background: #FFFFFF; color: #5C6E86; border: 1px solid #D3DCE9; border-radius: 10px; padding: 1px 8px; font-size: 10.5px; font-weight: 500; }

QPushButton { border: none; background: transparent; padding: 0; }
QPushButton[kind="primary"] { background: #2563EB; color: #FFFFFF; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="primary"]:hover { background: #1D4FD7; }
QPushButton[kind="primary"]:disabled { background: #A9C1F5; }
QPushButton[kind="ai"] { background: #6D4AFF; color: #FFFFFF; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="ai"]:hover { background: #5B39EE; }
QPushButton[kind="ai"]:disabled { background: #BFB0FF; }
QPushButton[kind="ghost"] { background: #FFFFFF; color: #33455F; border: 1px solid #D3DCE9; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="ghost"]:hover { background: #F8FAFD; border-color: #BCC9DC; }
QPushButton[kind="ghost"]:disabled { color: #A3AFBF; background: #F7F9FC; }
QPushButton[kind="soft"] { background: #EAF1FF; color: #2563EB; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="soft"]:hover { background: #DCE8FF; }
QPushButton[kind="danger"] { background: #E03131; color: #FFFFFF; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="danger"]:hover { background: #C92727; }
QPushButton[kind="dangerGhost"] { background: #FFFFFF; color: #E03131; border: 1px solid #D3DCE9; border-radius: 9px; padding: 0 14px; height: 34px; font-size: 12.5px; font-weight: 500; }
QPushButton[kind="dangerGhost"]:hover { background: #FFF6F6; border-color: #F8C9CC; }
QPushButton[kind="link"] { background: transparent; color: #2563EB; font-size: 11.5px; font-weight: 500; padding: 0; }
QPushButton[kind="icon"] { background: transparent; color: #5A6B83; border-radius: 8px; font-size: 15px; }
QPushButton[kind="icon"]:hover { background: #EEF2F8; }
QPushButton[kind="nav"] { background: transparent; color: #93A6BF; border-radius: 8px; height: 36px; text-align: left; padding: 0 10px; font-size: 12.5px; }
QPushButton[kind="nav"]:hover { background: rgba(255,255,255,0.06); color: #DDE7F4; }
QPushButton[kind="nav"][active="true"] { background: rgba(88,150,255,0.18); color: #FFFFFF; font-weight: 500; }
QPushButton[kind="nav"][live="true"] { color: #7DD3A8; }
QPushButton[kind="nav"][active="true"][live="true"] { color: #FFFFFF; }
QPushButton[kind="navlink"] { background: transparent; color: #8FA2BA; border-radius: 8px; height: 30px; text-align: left; padding: 0 10px; font-size: 12px; }
QPushButton[kind="navlink"]:hover { background: rgba(255,255,255,0.06); color: #DDE7F4; }
QPushButton[kind="seg"] { background: transparent; color: #64758D; border-radius: 8px; height: 27px; padding: 0 12px; font-size: 11.5px; font-weight: 500; }
QPushButton[kind="seg"]:hover { color: #16233A; }
QPushButton[kind="seg"]:checked { background: #FFFFFF; color: #16233A; border: 1px solid #E5EAF2; }
QPushButton[kind="tab"] { background: transparent; color: #64758D; border-radius: 8px; height: 30px; padding: 0 12px; font-size: 12px; font-weight: 500; }
QPushButton[kind="tab"]:hover { color: #16233A; }
QPushButton[kind="tab"]:checked { background: #FFFFFF; color: #16233A; border: 1px solid #E5EAF2; }
QPushButton[kind="chip"] { background: #FFFFFF; color: #5C6E86; border: 1px solid #D3DCE9; border-radius: 13px; height: 26px; padding: 0 10px; font-size: 11px; }
QPushButton[kind="chip"]:checked { background: #F0ECFF; color: #5338D6; border-color: #D9CEFF; }
QPushButton[kind="chip"]:disabled { color: #A9B4C3; background: #F7F9FC; }
QPushButton[kind="key"] { background: #F7F9FC; color: #16233A; border: 1px solid #E5EAF2; border-radius: 12px; font-size: 19px; font-weight: 500; min-height: 46px; }
QPushButton[kind="key"]:hover { background: #EEF3FB; border-color: #D3DCE9; }
QPushButton[kind="key"]:pressed { background: #E3ECFA; }
QPushButton[kind="cbtn"] { background: #F6F8FC; color: #33455F; border: 1px solid #E5EAF2; border-radius: 12px; font-size: 11.5px; font-weight: 500; padding: 6px 4px; min-height: 56px; }
QPushButton[kind="cbtn"]:hover { background: #EEF2F8; }
QPushButton[kind="cbtn"][on="true"] { background: #EAF1FF; color: #1D4FD7; border-color: #C7D9FF; }
QPushButton[kind="cbtn"][rec="true"][on="true"] { background: #E03131; color: #FFFFFF; border-color: #E03131; }
QPushButton[kind="cbtn"][ai="true"][on="true"] { background: #6D4AFF; color: #FFFFFF; border-color: #6D4AFF; }
QPushButton[kind="cbtn"][kind="hang"] , QPushButton[hang="true"] { background: #E03131; color: #FFFFFF; border-color: #E03131; }
QPushButton[hang="true"]:hover { background: #C92727; }
QPushButton[kind="popup"] { background: #FFFFFF; color: #33455F; border: 1px solid #D3DCE9; border-radius: 10px; min-height: 74px; font-size: 12.5px; font-weight: 600; }
QPushButton[kind="popup"]:hover { background: #F8FAFD; }
QPushButton[kind="popup"][accent="blue"] { background: #2563EB; color: #FFFFFF; border-color: #2563EB; }
QPushButton[kind="popup"][accent="ai"] { background: #6D4AFF; color: #FFFFFF; border-color: #6D4AFF; }
QPushButton[kind="popup"][accent="red"] { background: #FFFFFF; color: #E03131; border-color: #F8C9CC; }
QPushButton[kind="mailtest"] { background: #FFFFFF; color: #33455F; border: 1px solid #D3DCE9; border-radius: 9px; padding: 0 12px; height: 32px; font-size: 12px; }
QPushButton[kind="plain"] { background: transparent; color: #5A6B83; font-size: 12px; text-align: left; }
QPushButton[kind="plain"]:hover { color: #16233A; }

QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTextEdit {
  background: #FFFFFF; border: 1px solid #D3DCE9; border-radius: 9px; padding: 0 10px;
  min-height: 34px; font-size: 12.5px; color: #16233A; selection-background-color: #CFE0FF; selection-color: #16233A;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid #2563EB; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QPlainTextEdit:disabled { background: #F5F7FB; color: #A3AFBF; }
QLineEdit[big="true"] { font-size: 22px; font-weight: 500; font-family: "SF Mono", Menlo, Consolas, monospace; padding: 0 12px; min-height: 50px; border-radius: 12px; background: #F7F9FC; border: 1px solid #E5EAF2; letter-spacing: 1px; }
QLineEdit[big="true"]:focus { background: #FFFFFF; border: 1px solid #2563EB; }
QLineEdit[mono="true"] { font-family: "SF Mono", Menlo, Consolas, monospace; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox::down-arrow { image: none; width: 0; height: 0; }
QComboBox QAbstractItemView { background: #FFFFFF; border: 1px solid #E5EAF2; selection-background-color: #EAF1FF; selection-color: #16233A; outline: none; padding: 4px; }
QCheckBox { spacing: 6px; font-size: 12px; color: #33455F; }

QTableWidget { background: #FFFFFF; border: none; gridline-color: #EEF2F7; font-size: 12.5px; outline: none; }
QTableWidget::item { padding: 0 8px; border-bottom: 1px solid #EEF2F7; }
QTableWidget::item:selected { background: #F4F8FF; color: #16233A; }
QHeaderView::section { background: #FFFFFF; color: #8B99AD; border: none; border-bottom: 1px solid #E5EAF2; padding: 8px 8px; font-size: 11.5px; font-weight: 500; text-align: left; }
QTableCornerButton::section { background: #FFFFFF; border: none; }

QToolTip { background: #0E1A2B; color: #FFFFFF; border: none; padding: 5px 8px; font-size: 11.5px; }
QMenu { background: #FFFFFF; border: 1px solid #E5EAF2; padding: 4px; }
QMenu::item { padding: 6px 18px; border-radius: 6px; font-size: 12px; }
QMenu::item:selected { background: #EAF1FF; color: #16233A; }
QSlider::groove:horizontal { height: 4px; background: #DCE3EE; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #2563EB; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: #FFFFFF; border: 2px solid #2563EB; }
QProgressBar { background: #EEF2F8; border: none; border-radius: 3px; height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: #2563EB; border-radius: 3px; }

QFrame[segwrap="true"] { background: #EEF2F8; border: none; border-radius: 10px; }
QFrame[msg="ai"] { background: #F5F2FF; border: none; border-radius: 10px; }
QFrame[msg="cust"] { background: #F1F4F9; border: none; border-radius: 10px; }
QFrame[msg="agent"] { background: #EAF1FF; border: none; border-radius: 10px; }
QFrame[soft="true"] { background: #F7F9FC; border: 1px solid #E8EDF5; border-radius: 10px; }
QFrame[bar="true"] { background: #2563EB; border-radius: 2px; }
QFrame[bar="true"][paused="true"] { background: #C9D4E4; }
QFrame[accrow="true"] { background: #F7F9FC; border: 1px solid #E5EAF2; border-radius: 12px; }
QFrame[accrow="true"][active="true"] { background: #EAF1FF; border-color: #C7D9FF; }
QPushButton[recRow="true"] { background: #FFFFFF; border: 1px solid #E5EAF2; border-radius: 12px; text-align: left; padding: 0; }
QPushButton[recRow="true"]:hover { background: #F8FAFD; }
QPushButton[recRow="true"][active="true"] { background: #EAF1FF; border-color: #C7D9FF; }
QWidget#incPopup { background: #FFFFFF; border: 1px solid #D3DCE9; border-radius: 14px; }
QFrame#incTop { background: #FFF4F4; border: none; border-top-left-radius: 14px; border-top-right-radius: 14px; }
QWidget#modalCard { background: #FFFFFF; border: 1px solid #DCE3EE; border-radius: 16px; }
QWidget#drawerPanel { background: #FFFFFF; border-left: 1px solid #E5EAF2; }
QWidget#toastBox { background: #0E1A2B; border-radius: 12px; }
QWidget#toastBox[error="true"] { background: #B42318; }
QWidget#backdrop { background: rgba(14, 26, 43, 0.34); }
QWidget#pageRoot { background: #F3F6FB; }
QPushButton#quickRow { background: transparent; border: none; border-radius: 10px; text-align: left; padding: 0 4px; }
QPushButton#quickRow:hover { background: #F5F8FC; }
QPushButton#agentRow { background: #FFFFFF; border: 1px solid #E5EAF2; border-radius: 10px; text-align: left; padding: 0; }
QPushButton#agentRow:hover { background: #F8FAFD; border-color: #C7D9FF; }
QPushButton#pillBtn { background: #FFFFFF; color: #33455F; border: 1px solid #D3DCE9; border-radius: 15px; height: 30px; padding: 0 12px; font-size: 11.5px; font-weight: 500; }
QPushButton#pillBtn:hover { background: #F7F9FC; }
QPushButton#pillBtn[ai="true"] { background: #F5F2FF; color: #5338D6; border-color: #DDD3FF; }
QPushButton[sideLink="true"] { background: transparent; color: #8FA2BA; border: none; text-align: left; padding: 0; font-size: 11.5px; }
QPushButton[sideLink="true"]:hover { color: #DDE7F4; }
QPlainTextEdit#console { background: #0E1A2B; color: #C9D6E8; border: 1px solid #1C2B42; border-radius: 10px; padding: 10px; font-family: "SF Mono", Menlo, Consolas, monospace; font-size: 11.5px; min-height: 150px; }
QProgressBar#diskBar { background: #EEF2F8; border: none; border-radius: 3px; }

/* ---- 账号与线路 ---- */
QPushButton#accItem { background: #FFFFFF; border: 1px solid transparent; border-radius: 11px; text-align: left; padding: 0; }
QPushButton#accItem:hover { background: #F7FAFD; }
QPushButton#accItem[active="true"] { background: #EAF1FF; border: 1px solid #C7D9FF; }
QLabel#accIcon { background: #EDF2FA; color: #3F5C8C; border-radius: 9px; font-size: 15px; }
QLabel#accIconBig { background: #EAF1FF; color: #2563EB; border-radius: 10px; font-size: 17px; }
QFrame#accNote { background: #FAFBFD; border: 1px solid #EDF1F7; border-radius: 10px; }
QPushButton#accAdd { background: #FFFFFF; color: #5D708A; border: 1px dashed #C8D4E4; border-radius: 10px; height: 36px; font-size: 12px; font-weight: 500; text-align: center; }
QPushButton#accAdd:hover { border-color: #2563EB; color: #2563EB; background: #FAFCFF; }
QPushButton#accAdd::menu-indicator { image: none; width: 0px; }
QFrame#formFoot { background: #FAFBFD; border: none; border-top: 1px solid #E5EAF2; border-bottom-left-radius: 14px; border-bottom-right-radius: 14px; }
QPushButton[codecChip="true"] { background: #FFFFFF; color: #3F5169; border: 1px solid #D3DCE9; border-radius: 8px; padding: 0 9px; font-size: 11.5px; }
QPushButton[codecChip="true"]:hover { border-color: #BCC9DC; }
QPushButton[codecChip="true"]:checked { background: #EAF1FF; border-color: #C7D9FF; color: #1F53C9; font-weight: 600; }

/* ---- AI 接入 / 遥测 / 邮件 hero 与选项 ---- */
QFrame[card="true"][hero="true"] { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #F7F4FF, stop:1 #FCFBFF); border: 1px solid #E7E0FB; }
QFrame[card="true"][hero="true"][idle="true"] { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #F7F9FC, stop:1 #FCFDFF); border: 1px solid #E5ECF5; }
QLabel#connOrb { background: #6D4AFF; color: #FFFFFF; border-radius: 13px; font-size: 20px; }
QLabel#connOrb[idle="true"] { background: #94A3B8; }
QFrame[kpi="true"] { background: rgba(255,255,255,0.86); border: 1px solid #EBE5FB; border-radius: 10px; }
QFrame[kvRow="true"] { background: transparent; border: none; border-bottom: 1px solid #EDF0F7; }
QFrame[life="true"] { background: #FCFDFE; border: 1px solid #EDF1F7; border-radius: 10px; }
QLabel#lifeNum { background: #F0ECFF; color: #5338D6; border-radius: 6px; font-size: 10px; font-weight: 600; }
QLabel#lifeNum[close="true"] { background: #FDEBEC; color: #C62828; }
QFrame[srRow="true"] { background: transparent; border: none; border-top: 1px solid #F2F5FA; }
QFrame[optBox="true"] { background: #FCFDFE; border: 1px solid #EDF1F7; border-radius: 11px; }
QFrame[heroBox="true"] { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #F8FAFD, stop:1 #FCFDFF); border: 1px solid #E7EDF6; border-radius: 12px; }
QFrame[heroBox="true"][on="true"] { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #F2F7FF, stop:1 #FBFDFF); border: 1px solid #D5E3FF; }
QWidget[dim="true"] QLineEdit, QWidget[dim="true"] QComboBox { background: #F5F7FB; color: #8C9BB0; }
)QSS");
}

}  // namespace calldesk::ui
