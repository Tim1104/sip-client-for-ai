// SPDX-License-Identifier: GPL-3.0-or-later
// 通话记录：筛选标签、搜索防抖、时间范围、表格、分页、导出 CSV、行点击打开详情抽屉
#include <QCoreApplication>
#include <QComboBox>
#include <QDateEdit>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

HistoryView::HistoryView(AppController* ctrl, UiHost* host, QWidget* parent)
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
    const TabDef defs[] = {{"all", QT_TRANSLATE_NOOP("calldesk", "全部")}, {"in", QT_TRANSLATE_NOOP("calldesk", "呼入")}, {"out", QT_TRANSLATE_NOOP("calldesk", "呼出")}, {"missed", QT_TRANSLATE_NOOP("calldesk", "未接")}, {"ai", QT_TRANSLATE_NOOP("calldesk", "AI 处理")}};
    for (const auto& d : defs) {
        auto* b = btn(QCoreApplication::translate("calldesk", d.label), "tab", segw);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(30);
        const QString id = QString::fromUtf8(d.id);
        b->setProperty("filterId", id);
        if (id == "all") b->setChecked(true);
        connect(b, &QPushButton::clicked, this, [this, id]() {
            filter_ = id;
            query_changed();
        });
        sh->addWidget(b);
        tabs_.append(b);
    }
    tb->addWidget(segw);

    search_edit_ = new QLineEdit(this);
    search_edit_->setPlaceholderText(QCoreApplication::translate("calldesk", "搜索号码、联系人、流水号"));
    search_edit_->setClearButtonEnabled(true);
    search_edit_->setFixedWidth(230);
    tb->addWidget(search_edit_);

    auto* range = new QComboBox(this);
    range->addItem(QCoreApplication::translate("calldesk", "今天"), 0);
    range->addItem(QCoreApplication::translate("calldesk", "近 7 天"), 1);
    range->addItem(QCoreApplication::translate("calldesk", "近 30 天"), 2);
    range->addItem(QCoreApplication::translate("calldesk", "自定义日期"), 3);
    range->setCurrentIndex(1);
    range->setFixedWidth(118);
    tb->addWidget(range);

    custom_range_ = new QWidget(this);
    auto* crh = new QHBoxLayout(custom_range_);
    crh->setContentsMargins(0, 0, 0, 0);
    crh->setSpacing(6);
    from_date_ = new QDateEdit(QDate::currentDate().addDays(-6), custom_range_);
    from_date_->setCalendarPopup(true);
    from_date_->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    from_date_->setFixedWidth(118);
    to_date_ = new QDateEdit(QDate::currentDate(), custom_range_);
    to_date_->setCalendarPopup(true);
    to_date_->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    to_date_->setFixedWidth(118);
    crh->addWidget(from_date_);
    crh->addWidget(label(QCoreApplication::translate("calldesk", "至"), 12, 400, "#7B8BA3", custom_range_));
    crh->addWidget(to_date_);
    custom_range_->hide();
    tb->addWidget(custom_range_);
    tb->addStretch(1);

    auto* export_btn = btn(QCoreApplication::translate("calldesk", "导出"), "ghost", this);
    export_btn->setFocusPolicy(Qt::NoFocus);
    connect(export_btn, &QPushButton::clicked, this, [this]() { export_csv(); });
    tb->addWidget(export_btn);
    v->addLayout(tb);

    // 表格卡片
    auto* cardw = card(this);
    auto* cl = new QVBoxLayout(cardw);
    cl->setContentsMargins(0, 8, 0, 0);
    cl->setSpacing(0);
    table_ = new QTableWidget(cardw);
    table_->setColumnCount(6);
    table_->setHorizontalHeaderLabels({QCoreApplication::translate("calldesk", "联系人 / 号码"), QCoreApplication::translate("calldesk", "方向"),
                                       QCoreApplication::translate("calldesk", "通话结果"), QCoreApplication::translate("calldesk", "时长"), QCoreApplication::translate("calldesk", "时间"),
                                       QCoreApplication::translate("calldesk", "线路 / 录音与转写")});
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(50);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setFocusPolicy(Qt::NoFocus);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    table_->setColumnWidth(1, 70);
    table_->setColumnWidth(2, 88);
    table_->setColumnWidth(3, 64);
    table_->setColumnWidth(4, 118);
    connect(table_, &QTableWidget::cellClicked, this, [this](int row, int) { open_row(row); });
    cl->addWidget(table_, 1);

    auto* ft = new QWidget(cardw);
    auto* fh = new QHBoxLayout(ft);
    fh->setContentsMargins(14, 8, 14, 10);
    fh->setSpacing(8);
    pager_info_ = label(QCoreApplication::translate("calldesk", "共 0 条记录"), 11.5, 400, "#7B8BA3", ft);
    fh->addWidget(pager_info_);
    fh->addStretch(1);
    prev_ = btn(QCoreApplication::translate("calldesk", "上一页"), "ghost", ft);
    next_ = btn(QCoreApplication::translate("calldesk", "下一页"), "ghost", ft);
    for (auto* b : {prev_, next_}) {
        b->setFixedHeight(30);
        b->setFocusPolicy(Qt::NoFocus);
        fh->addWidget(b);
    }
    connect(prev_, &QPushButton::clicked, this, [this]() {
        if (page_ > 1) {
            --page_;
            reload();
        }
    });
    connect(next_, &QPushButton::clicked, this, [this]() {
        if (page_ * page_size_ < total_) {
            ++page_;
            reload();
        }
    });
    cl->addWidget(ft);
    v->addWidget(cardw, 1);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(250);
    connect(debounce_, &QTimer::timeout, this, [this]() {
        search_ = search_edit_->text().trimmed();
        query_changed();
    });
    connect(search_edit_, &QLineEdit::textChanged, this, [this](const QString&) { debounce_->start(); });
    connect(range, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, range](int) {
        range_ = range->currentData().toInt();
        custom_range_->setVisible(range_ == 3);
        query_changed();
    });
    connect(from_date_, &QDateEdit::dateChanged, this, [this](const QDate&) {
        if (range_ == 3) query_changed();
    });
    connect(to_date_, &QDateEdit::dateChanged, this, [this](const QDate&) {
        if (range_ == 3) query_changed();
    });
    reload();
}

void HistoryView::query_changed() {
    page_ = 1;
    reload();
}

void HistoryView::reload() {
    if (!ctrl_) return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    CallRecordQuery q;
    q.filter = ss(filter_);
    q.search = ss(search_);
    q.limit = page_size_;
    q.offset = (page_ - 1) * page_size_;
    q.descending = true;
    int64_t from = 0;
    int64_t to = 0;
    if (range_ == 0) {
        from = start_of_day_local(now);
    } else if (range_ == 1) {
        from = start_of_day_local(now) - 6 * 86400000LL;
    } else if (range_ == 2) {
        from = start_of_day_local(now) - 29 * 86400000LL;
    } else {
        from = start_of_day_local(from_date_->date().startOfDay().toMSecsSinceEpoch());
        to = start_of_day_local(to_date_->date().startOfDay().toMSecsSinceEpoch()) + 86400000LL - 1;
        if (to < from) std::swap(from, to);
    }
    q.from_ms = from;
    q.to_ms = to;
    total_ = ctrl_->records().count(q);
    const int pages = qMax(1, (total_ + page_size_ - 1) / page_size_);
    if (page_ > pages) {
        page_ = pages;
        q.offset = (page_ - 1) * page_size_;
    }
    const auto rows = ctrl_->records().list(q);
    // 诊断：记录本次查询的关键结果，便于定位「通话结束后新记录不显示」问题
    ctrl_->diag().info("ui", "HISTORY_RELOAD range=" + std::to_string(range_) +
                                 " filter=" + ss(filter_) + " from=" + std::to_string(from) +
                                 " total=" + std::to_string(total_) +
                                 " rows=" + std::to_string(rows.size()) +
                                 " front=" + (rows.empty() ? std::string("-") : rows.front().id),
                       now);
    const QString sig = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8")
                            .arg(filter_, search_)
                            .arg(range_)
                            .arg(page_)
                            .arg(from)
                            .arg(to)
                            .arg(total_)
                            .arg(rows.empty() ? QStringLiteral("-") : qs(rows.front().id));
    if (sig == loaded_sig_) return;
    loaded_sig_ = sig;

    // 账号名称映射
    std::map<std::string, std::string> acc_names;
    for (const auto& a : ctrl_->accounts().list_all()) acc_names[a.id] = a.name;

    table_->setRowCount(0);
    table_->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const CallRecord& r = rows[i];
        table_->setRowHeight(i, 50);

        // 0: 联系人 / 号码
        auto* item = new QTableWidgetItem();
        item->setData(Qt::UserRole, qs(r.id));
        table_->setItem(i, 0, item);
        auto* w0 = new QWidget(table_);
        auto* h0 = new QHBoxLayout(w0);
        h0->setContentsMargins(8, 4, 4, 4);
        h0->setSpacing(8);
        auto* av = new Avatar(initials_of(r.contact_name, r.number), 28, w0);
        const auto colors = avatar_colors(r.contact_name.empty() ? r.number : r.contact_name);
        av->set_colors(colors.first, colors.second);
        av->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        h0->addWidget(av);
        auto* tv = new QVBoxLayout();
        tv->setContentsMargins(0, 0, 0, 0);
        tv->setSpacing(1);
        auto* nl = new QLabel(r.contact_name.empty() ? QCoreApplication::translate("calldesk", "陌生号码") : qs(r.contact_name), w0);
        nl->setStyleSheet("font-size:12.5px; font-weight:600; color:#16233A; background:transparent;");
        auto* sl = new QLabel(qs(format_dial_display(r.number)), w0);
        sl->setStyleSheet("font-size:11px; color:#7B8BA3; background:transparent;");
        tv->addWidget(nl);
        tv->addWidget(sl);
        h0->addLayout(tv, 1);
        table_->setCellWidget(i, 0, w0);

        // 1: 方向
        auto* w1 = new QWidget(table_);
        auto* h1 = new QHBoxLayout(w1);
        h1->setContentsMargins(8, 0, 2, 0);
        auto* dl = new QLabel(dir_html(r.direction, r.result), w1);
        dl->setTextFormat(Qt::RichText);
        dl->setStyleSheet("font-size:12px; background:transparent;");
        h1->addWidget(dl);
        h1->addStretch(1);
        table_->setCellWidget(i, 1, w1);

        // 2: 结果 chip
        auto* w2 = new QWidget(table_);
        auto* h2 = new QHBoxLayout(w2);
        h2->setContentsMargins(8, 0, 2, 0);
        h2->addWidget(chip(result_label(r.result), result_chip_kind(r.result), w2));
        h2->addStretch(1);
        table_->setCellWidget(i, 2, w2);

        // 3: 时长
        auto* w3 = new QWidget(table_);
        auto* h3 = new QHBoxLayout(w3);
        h3->setContentsMargins(8, 0, 2, 0);
        auto* tl = new QLabel(r.duration_sec > 0 ? dur_sec(r.duration_sec) : QStringLiteral("00:00"), w3);
        tl->setStyleSheet(r.duration_sec > 0 ? "font-size:12px; color:#33455F; background:transparent;"
                                              : "font-size:12px; color:#A3AFBF; background:transparent;");
        h3->addWidget(tl);
        h3->addStretch(1);
        table_->setCellWidget(i, 3, w3);

        // 4: 时间
        auto* w4 = new QWidget(table_);
        auto* h4 = new QHBoxLayout(w4);
        h4->setContentsMargins(8, 0, 2, 0);
        auto* ml = new QLabel(fmt_record_time(r.started_at, now), w4);
        ml->setStyleSheet("font-size:12px; color:#5A6B83; background:transparent;");
        h4->addWidget(ml);
        h4->addStretch(1);
        table_->setCellWidget(i, 4, w4);

        // 5: 线路 / 录音与转写
        QString acc = QStringLiteral("—");
        auto it = acc_names.find(r.account_id);
        if (it != acc_names.end() && !it->second.empty()) acc = qs(it->second);
        QString recinfo;
        QString rec_color = "#5A6B83";
        if (!r.recording_id.empty()) {
            if (r.transcript_status == "done") {
                recinfo = QCoreApplication::translate("calldesk", "录音 · 已转写");
                rec_color = "#1F53C9";
            } else if (r.transcript_status == "pending" || r.transcript_status == "processing") {
                recinfo = QCoreApplication::translate("calldesk", "录音 · 转写中");
                rec_color = "#9A5B00";
            } else if (r.transcript_status == "failed") {
                recinfo = QCoreApplication::translate("calldesk", "录音 · 转写失败");
                rec_color = "#C62828";
            } else {
                recinfo = QCoreApplication::translate("calldesk", "录音");
                rec_color = "#1F53C9";
            }
        } else if (r.caller_kind == "extension") {
            recinfo = QCoreApplication::translate("calldesk", "内线未录音");
            rec_color = "#8B99AD";
        } else {
            recinfo = QCoreApplication::translate("calldesk", "未产生录音");
            rec_color = "#8B99AD";
        }
        auto* w5 = new QWidget(table_);
        auto* h5 = new QHBoxLayout(w5);
        h5->setContentsMargins(8, 0, 4, 0);
        h5->setSpacing(6);
        auto* al = new QLabel(acc, w5);
        al->setStyleSheet("font-size:12px; color:#33455F; background:transparent;");
        auto* sep = new QLabel(QStringLiteral("·"), w5);
        sep->setStyleSheet("font-size:12px; color:#B4C0D2; background:transparent;");
        auto* rl = new QLabel(recinfo, w5);
        rl->setStyleSheet(QStringLiteral("font-size:12px; color:%1; background:transparent;").arg(rec_color));
        h5->addWidget(al);
        h5->addWidget(sep);
        h5->addWidget(rl);
        h5->addStretch(1);
        table_->setCellWidget(i, 5, w5);
    }
    if (rows.empty()) {
        // 空状态提示：用表格上方浮层不方便，此处用分页栏文案提示
        pager_info_->setText(QCoreApplication::translate("calldesk", "共 0 条记录 · 当前筛选条件下没有通话记录"));
    } else {
        pager_info_->setText(QCoreApplication::translate("calldesk", "共 %1 条记录 · %2 / %3 页").arg(total_).arg(page_).arg(pages));
    }
    prev_->setEnabled(page_ > 1);
    next_->setEnabled(page_ * page_size_ < total_);
}

void HistoryView::export_csv() {
    if (!ctrl_) return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    CallRecordQuery q;
    q.filter = ss(filter_);
    q.search = ss(search_);
    q.limit = 100000;
    q.offset = 0;
    q.descending = true;
    if (range_ == 0) {
        q.from_ms = start_of_day_local(now);
    } else if (range_ == 1) {
        q.from_ms = start_of_day_local(now) - 6 * 86400000LL;
    } else if (range_ == 2) {
        q.from_ms = start_of_day_local(now) - 29 * 86400000LL;
    } else {
        q.from_ms = start_of_day_local(from_date_->date().startOfDay().toMSecsSinceEpoch());
        q.to_ms = start_of_day_local(to_date_->date().startOfDay().toMSecsSinceEpoch()) + 86400000LL - 1;
    }
    const auto rows = ctrl_->records().list(q);
    const bool mask = ctrl_->settings().get_bool("recording.mask_sensitive", true);
    const std::string csv = CallRecordRepository::to_csv(rows, mask);
    const QString target = QFileDialog::getSaveFileName(this, QCoreApplication::translate("calldesk", "导出通话记录"),
                                                       QDir::homePath() + QCoreApplication::translate("calldesk", "/通话记录.csv"),
                                                       QCoreApplication::translate("calldesk", "CSV 文件 (*.csv)"));
    if (target.isEmpty()) return;
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly)) {
        host_->toast(QCoreApplication::translate("calldesk", "导出失败：%1").arg(f.errorString()), true);
        return;
    }
    f.write(csv.data(), static_cast<qint64>(csv.size()));
    f.close();
    host_->toast(QCoreApplication::translate("calldesk", "已导出 %1 条记录到 %2").arg(rows.size()).arg(target));
}

void HistoryView::open_row(int row) {
    if (!ctrl_ || !table_) return;
    QTableWidgetItem* it = table_->item(row, 0);
    if (!it) return;
    const std::string id = ss(it->data(Qt::UserRole).toString());
    CallRecord rec;
    if (!ctrl_->records().get(id, rec)) return;
    const bool connected = rec.duration_sec > 0 || rec.result == "answered" || rec.result == "ai_done" ||
                           rec.result == "transferred" || !rec.recording_id.empty();
    if (!connected) {
        host_->toast(QCoreApplication::translate("calldesk", "该记录未接通，未产生录音与转写"));
        return;
    }
    host_->open_record_drawer(qs(id));
}

void HistoryView::refresh() { reload(); }

}  // namespace calldesk::ui
