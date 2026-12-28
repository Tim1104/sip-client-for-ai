// SPDX-License-Identifier: GPL-3.0-or-later
// 录音与转写：汇总卡、筛选与全文搜索、录音列表、详情（播放器/转写全文高亮/摘要/通话信息）、回收站恢复
#include <QCoreApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

namespace {

QString highlight_kw(const QString& escaped_text, const QString& escaped_kw) {
    if (escaped_kw.isEmpty()) return escaped_text;
    QString out;
    int pos = 0;
    while (true) {
        const int idx = escaped_text.indexOf(escaped_kw, pos, Qt::CaseInsensitive);
        if (idx < 0) {
            out += escaped_text.mid(pos);
            break;
        }
        out += escaped_text.mid(pos, idx - pos);
        out += QStringLiteral("<mark style='background:#FFF0A8; color:#16233A'>") +
               escaped_text.mid(idx, escaped_kw.size()) + QStringLiteral("</mark>");
        pos = idx + escaped_kw.size();
    }
    return out;
}

QString kv(const QString& k, const QString& v) {
    return QStringLiteral("<tr><td width='96' valign='top' style='color:#8B99AD; font-size:11.5px; padding:4px 0'>%1</td>"
                          "<td valign='top' style='color:#16233A; font-size:12.5px; padding:4px 0'>%2</td></tr>")
        .arg(k.toHtmlEscaped(), v);
}

}  // namespace

RecordingsView::RecordingsView(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(22, 20, 22, 16);
    v->setSpacing(14);

    // 汇总卡
    auto* stats = new QHBoxLayout();
    stats->setSpacing(14);
    auto mk_stat = [&](const QString& caption, QLabel*& out) {
        auto* c = card(this);
        auto* l = new QVBoxLayout(c);
        l->setContentsMargins(18, 14, 18, 14);
        l->setSpacing(3);
        out = label(QStringLiteral("—"), 22, 700, "#16233A", c);
        l->addWidget(out);
        l->addWidget(label(caption, 11.5, 400, "#7B8BA3", c));
        stats->addWidget(c, 1);
    };
    mk_stat(QCoreApplication::translate("calldesk", "本月录音（条）"), stat_month_);
    mk_stat(QCoreApplication::translate("calldesk", "转写完成率"), stat_rate_);
    mk_stat(QCoreApplication::translate("calldesk", "存储占用"), stat_storage_);
    mk_stat(QCoreApplication::translate("calldesk", "留存策略 · 到期自动删除"), stat_retention_);
    v->addLayout(stats);

    auto* main = new QHBoxLayout();
    main->setSpacing(16);

    // 左：录音列表
    auto* lc = card(this);
    lc->setFixedWidth(396);
    auto* lv = new QVBoxLayout(lc);
    lv->setContentsMargins(16, 14, 16, 12);
    lv->setSpacing(8);
    auto* lh = new QHBoxLayout();
    lh->addWidget(label(QCoreApplication::translate("calldesk", "录音列表"), 14, 600));
    lh->addStretch(1);
    trash_btn_ = btn(QCoreApplication::translate("calldesk", "回收站"), "link", lc);
    trash_btn_->setFocusPolicy(Qt::NoFocus);
    lh->addWidget(trash_btn_);
    lv->addLayout(lh);

    search_edit_ = new QLineEdit(lc);
    search_edit_->setPlaceholderText(QCoreApplication::translate("calldesk", "搜索联系人、号码或转写关键词"));
    search_edit_->setClearButtonEnabled(true);
    lv->addWidget(search_edit_);

    auto* fr = new QHBoxLayout();
    fr->setSpacing(6);
    dir_combo_ = new QComboBox(lc);
    dir_combo_->addItem(QCoreApplication::translate("calldesk", "全部方向"), QString());
    dir_combo_->addItem(QCoreApplication::translate("calldesk", "呼入"), QStringLiteral("in"));
    dir_combo_->addItem(QCoreApplication::translate("calldesk", "呼出"), QStringLiteral("out"));
    tr_combo_ = new QComboBox(lc);
    tr_combo_->addItem(QCoreApplication::translate("calldesk", "全部转写"), QString());
    tr_combo_->addItem(QCoreApplication::translate("calldesk", "已转写"), QStringLiteral("done"));
    tr_combo_->addItem(QCoreApplication::translate("calldesk", "未转写"), QStringLiteral("pending"));
    ai_combo_ = new QComboBox(lc);
    ai_combo_->addItem(QCoreApplication::translate("calldesk", "全部通话"), -1);
    ai_combo_->addItem(QCoreApplication::translate("calldesk", "仅人工"), 0);
    ai_combo_->addItem(QCoreApplication::translate("calldesk", "仅 AI"), 1);
    for (auto* c : {dir_combo_, tr_combo_, ai_combo_}) {
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        fr->addWidget(c, 1);
    }
    lv->addLayout(fr);

    auto* list_scroll = new QScrollArea(lc);
    list_scroll->setWidgetResizable(true);
    list_scroll->setFrameShape(QFrame::NoFrame);
    list_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_box_ = new QWidget(list_scroll);
    auto* lbl = new QVBoxLayout(list_box_);
    lbl->setContentsMargins(0, 0, 6, 0);
    lbl->setSpacing(6);
    list_scroll->setWidget(list_box_);
    lv->addWidget(list_scroll, 1);
    main->addWidget(lc);

    // 右：录音详情
    auto* rc = card(this);
    auto* rv = new QVBoxLayout(rc);
    rv->setContentsMargins(20, 16, 20, 14);
    rv->setSpacing(10);
    auto* dh = new QHBoxLayout();
    dh->setSpacing(8);
    auto* dv = new QVBoxLayout();
    dv->setContentsMargins(0, 0, 0, 0);
    dv->setSpacing(3);
    auto* th = new QHBoxLayout();
    th->setSpacing(6);
    detail_title_ = label(QCoreApplication::translate("calldesk", "录音详情"), 16, 600, "#16233A", rc);
    detail_chip_ = chip(QCoreApplication::translate("calldesk", "未选择"), "gray", rc);
    th->addWidget(detail_title_);
    th->addWidget(detail_chip_);
    th->addStretch(1);
    dv->addLayout(th);
    detail_sub_ = label(QCoreApplication::translate("calldesk", "从左侧选择一条录音查看转写全文、摘要与通话信息"), 11.5, 400, "#7B8BA3", rc);
    dv->addWidget(detail_sub_);
    dh->addLayout(dv, 1);
    auto* dl_btn = btn(QCoreApplication::translate("calldesk", "下载录音"), "ghost", rc);
    dl_btn->setFixedHeight(30);
    dl_btn->setFocusPolicy(Qt::NoFocus);
    connect(dl_btn, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || selected_.empty()) return;
        RecordingRow row;
        if (!ctrl_->recordings().get(selected_, row) || !QFile::exists(qs(row.file_path))) {
            host_->toast(QCoreApplication::translate("calldesk", "录音文件不存在或已被清理"), true);
            return;
        }
        const QString target = QFileDialog::getSaveFileName(
            this, QCoreApplication::translate("calldesk", "下载录音"), QDir::homePath() + QStringLiteral("/") + qs(row.file_name),
            QCoreApplication::translate("calldesk", "WAV 录音 (*.wav);;所有文件 (*)"));
        if (target.isEmpty()) return;
        if (QFile::exists(target)) QFile::remove(target);
        if (QFile::copy(qs(row.file_path), target))
            host_->toast(QCoreApplication::translate("calldesk", "录音已保存：%1").arg(target));
        else
            host_->toast(QCoreApplication::translate("calldesk", "保存录音失败，请检查目标目录权限"), true);
    });
    dh->addWidget(dl_btn, 0, Qt::AlignTop);
    rv->addLayout(dh);

    player_ = new PlayerWidget(rc);
    rv->addWidget(player_);

    auto* tw = new QFrame(rc);
    tw->setProperty("segwrap", true);
    auto* thl = new QHBoxLayout(tw);
    thl->setContentsMargins(3, 3, 3, 3);
    thl->setSpacing(3);
    tab_tr_ = btn(QCoreApplication::translate("calldesk", "转写全文"), "tab", tw);
    tab_sum_ = btn(QCoreApplication::translate("calldesk", "AI 摘要"), "tab", tw);
    tab_info_ = btn(QCoreApplication::translate("calldesk", "通话信息"), "tab", tw);
    for (auto* t : {tab_tr_, tab_sum_, tab_info_}) {
        t->setCheckable(true);
        t->setAutoExclusive(true);
        t->setFocusPolicy(Qt::NoFocus);
        t->setFixedHeight(30);
        thl->addWidget(t);
    }
    thl->addStretch(1);
    tab_tr_->setChecked(true);
    rv->addWidget(tw, 0, Qt::AlignLeft);

    panes_ = new QStackedWidget(rc);
    auto make_scroll = [&](QWidget*& holder, QLabel*& out) {
        holder = new QWidget(panes_);
        auto* hv = new QVBoxLayout(holder);
        hv->setContentsMargins(0, 0, 0, 0);
        hv->setSpacing(6);
        auto* area = new QScrollArea(holder);
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        out = new QLabel(area);
        out->setWordWrap(true);
        out->setTextFormat(Qt::RichText);
        out->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        out->setTextInteractionFlags(Qt::TextSelectableByMouse);
        out->setStyleSheet("font-size:12.5px; color:#16233A; background:transparent;");
        out->setContentsMargins(2, 4, 8, 8);
        area->setWidget(out);
        hv->addWidget(area, 1);
        panes_->addWidget(holder);
    };

    // 页 0：转写全文（带站内搜索）
    {
        QWidget* holder = new QWidget(panes_);
        auto* hv = new QVBoxLayout(holder);
        hv->setContentsMargins(0, 0, 0, 0);
        hv->setSpacing(6);
        auto* sh = new QHBoxLayout();
        sh->setSpacing(8);
        tr_search_ = new QLineEdit(holder);
        tr_search_->setPlaceholderText(QCoreApplication::translate("calldesk", "在转写全文中搜索关键词"));
        tr_search_->setClearButtonEnabled(true);
        sh->addWidget(tr_search_, 1);
        tr_hits_ = chip(QCoreApplication::translate("calldesk", "未搜索"), "gray", holder);
        sh->addWidget(tr_hits_);
        hv->addLayout(sh);
        auto* area = new QScrollArea(holder);
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        tr_text_ = new QLabel(area);
        tr_text_->setWordWrap(true);
        tr_text_->setTextFormat(Qt::RichText);
        tr_text_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        tr_text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        tr_text_->setStyleSheet("font-size:12.5px; color:#16233A; background:transparent;");
        tr_text_->setContentsMargins(2, 4, 8, 8);
        area->setWidget(tr_text_);
        hv->addWidget(area, 1);
        tr_note_ = label(QString(), 11, 400, "#8B99AD", holder);
        hv->addWidget(tr_note_);
        panes_->addWidget(holder);
        connect(tr_search_, &QLineEdit::textChanged, this, [this](const QString&) { render_transcript(); });
    }
    {
        QWidget* holder = nullptr;
        make_scroll(holder, sum_text_);
    }
    {
        QWidget* holder = nullptr;
        make_scroll(holder, info_text_);
    }
    rv->addWidget(panes_, 1);

    restore_btn_ = btn(QCoreApplication::translate("calldesk", "从回收站恢复"), "primary", rc);
    restore_btn_->setFixedHeight(32);
    restore_btn_->setFocusPolicy(Qt::NoFocus);
    restore_btn_->hide();
    rv->addWidget(restore_btn_, 0, Qt::AlignLeft);
    main->addWidget(rc, 1);
    v->addLayout(main, 1);

    connect(tab_tr_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(0); });
    connect(tab_sum_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(1); });
    connect(tab_info_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(2); });

    connect(trash_btn_, &QPushButton::clicked, this, [this]() {
        filters_.trash = !filters_.trash;
        selected_.clear();
        loaded_list_sig_.clear();
        reload_list();
        update_stats();
        trash_btn_->setText(filters_.trash ? QCoreApplication::translate("calldesk", "← 返回列表") : QCoreApplication::translate("calldesk", "回收站"));
    });
    connect(search_edit_, &QLineEdit::textChanged, this, [this](const QString& t) {
        filters_.search = t.trimmed();
        reload_list();
    });
    connect(dir_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        filters_.direction = dir_combo_->currentData().toString();
        reload_list();
    });
    connect(tr_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        filters_.transcript = tr_combo_->currentData().toString();
        reload_list();
    });
    connect(ai_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        filters_.ai = ai_combo_->currentData().toInt();
        reload_list();
    });
    connect(restore_btn_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || selected_.empty()) return;
        const std::string trash_dir = RecordingRepository::default_trash_dir(ctrl_->media().config().dir);
        if (ctrl_->recordings().restore_from_trash(selected_, trash_dir)) {
            host_->toast(QCoreApplication::translate("calldesk", "录音 %1 已从回收站恢复").arg(qs(selected_)));
            selected_.clear();
            loaded_list_sig_.clear();
            refresh();
        } else {
            host_->toast(QCoreApplication::translate("calldesk", "恢复失败：录音文件可能已被清理"), true);
        }
    });
    refresh();
}

void RecordingsView::update_stats() {
    if (!ctrl_) return;
    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    const int days = ctrl_->settings().get_int("recording.retention_days", 180);
    const RecordingStats st = ctrl_->recordings().stats(now, days, ctrl_->media().dir_size_bytes());
    stat_month_->setText(QString::number(st.month_count));
    stat_rate_->setText(QStringLiteral("%1%").arg(st.transcript_done_percent));
    stat_storage_->setText(fmt_size(st.storage_bytes));
    stat_retention_->setText(st.retention_days > 0 ? QCoreApplication::translate("calldesk", "%1 天").arg(st.retention_days)
                                                   : QCoreApplication::translate("calldesk", "永久保留"));
}

void RecordingsView::reload_list() {
    if (!ctrl_) return;
    RecordingQuery q;
    q.search = ss(filters_.search);
    q.direction = ss(filters_.direction);
    q.transcript = ss(filters_.transcript);
    q.ai_filter = filters_.ai;
    q.trash_only = filters_.trash;
    q.limit = 50;
    q.offset = 0;
    const auto rows = ctrl_->recordings().list(q);
    QString sig = QStringLiteral("%1|%2|%3|%4|%5|%6").arg(filters_.search, filters_.direction, filters_.transcript)
                      .arg(filters_.ai)
                      .arg(filters_.trash ? 1 : 0)
                      .arg(rows.size());
    for (const auto& r : rows) sig += QStringLiteral("|%1:%2:%3").arg(qs(r.id)).arg(r.deleted_at).arg(r.transcript_status.size());
    if (sig == loaded_list_sig_) return;
    loaded_list_sig_ = sig;

    const int64_t now = QDateTime::currentMSecsSinceEpoch();
    auto* lay = qobject_cast<QVBoxLayout*>(list_box_->layout());
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    bool selected_found = false;
    for (const auto& r : rows) {
        if (r.id == selected_) selected_found = true;
        auto* row = new QPushButton(list_box_);
        row->setProperty("recRow", true);
        row->setProperty("active", r.id == selected_);
        row->setProperty("recId", qs(r.id));
        row->setFixedHeight(62);
        row->setCursor(Qt::PointingHandCursor);
        row->setFocusPolicy(Qt::NoFocus);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(10, 7, 10, 7);
        rl->setSpacing(8);
        auto* av = new Avatar(initials_of(r.contact_name, r.number), 30, row);
        const auto colors = avatar_colors(r.contact_name.empty() ? r.number : r.contact_name);
        av->set_colors(colors.first, colors.second);
        av->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        rl->addWidget(av);
        auto* tv = new QVBoxLayout();
        tv->setContentsMargins(0, 0, 0, 0);
        tv->setSpacing(2);
        auto* nl = new QLabel(r.contact_name.empty() ? qs(format_dial_display(r.number))
                                                     : qs(r.contact_name) + QStringLiteral(" · ") + qs(format_dial_display(r.number)),
                              row);
        nl->setStyleSheet("font-size:12.5px; font-weight:600; color:#16233A; background:transparent;");
        nl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tv->addWidget(nl);
        QString sub = fmt_record_time(r.started_at, now) + QStringLiteral(" · ") + dur_sec(r.duration_sec) +
                      QStringLiteral(" · ") + dir_label(r.direction);
        auto* sl = new QLabel(sub, row);
        sl->setStyleSheet("font-size:11px; color:#7B8BA3; background:transparent;");
        sl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tv->addWidget(sl);
        rl->addLayout(tv, 1);

        auto* chips = new QVBoxLayout();
        chips->setContentsMargins(0, 0, 0, 0);
        chips->setSpacing(3);
        auto* c1 = chip(r.ai_involved ? QCoreApplication::translate("calldesk", "AI 处理") : QCoreApplication::translate("calldesk", "人工"),
                        r.ai_involved ? "purple" : "gray", row);
        c1->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto* c2 = chip(r.deleted_at > 0 ? QCoreApplication::translate("calldesk", "回收站") : transcript_label(r.transcript_status),
                        r.deleted_at > 0 ? "amber" : transcript_chip_kind(r.transcript_status), row);
        c2->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        c1->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        c2->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        chips->addWidget(c1, 0, Qt::AlignRight);
        chips->addWidget(c2, 0, Qt::AlignRight);
        rl->addLayout(chips);

        const std::string rid = r.id;
        connect(row, &QPushButton::clicked, this, [this, rid]() {
            selected_ = rid;
            const auto buttons = list_box_->findChildren<QPushButton*>();
            for (QPushButton* b : buttons) {
                if (!b->property("recRow").toBool()) continue;
                const bool active = b->property("recId").toString() == qs(rid);
                if (b->property("active").toBool() != active) set_prop(b, "active", active);
            }
            load_detail(rid);
        });
        lay->addWidget(row);
    }
    if (rows.empty()) {
        auto* empty = label(filters_.trash ? QCoreApplication::translate("calldesk", "回收站为空") : QCoreApplication::translate("calldesk", "暂无录音记录"),
                            12, 400, "#8B99AD", list_box_);
        empty->setAlignment(Qt::AlignCenter);
        empty->setContentsMargins(0, 30, 0, 0);
        lay->addWidget(empty);
    }
    lay->addStretch(1);

    if (!rows.empty() && !selected_found) {
        selected_ = rows.front().id;
        load_detail(selected_);
        const auto buttons = list_box_->findChildren<QPushButton*>();
        for (QPushButton* b : buttons) {
            if (b->property("recRow").toBool() && b->property("recId").toString() == qs(selected_))
                set_prop(b, "active", true);
        }
    } else if (rows.empty()) {
        selected_.clear();
        loaded_detail_.clear();
        detail_title_->setText(QCoreApplication::translate("calldesk", "录音详情"));
        set_chip(detail_chip_, QCoreApplication::translate("calldesk", "未选择"), "gray");
        detail_sub_->setText(QCoreApplication::translate("calldesk", "从左侧选择一条录音查看转写全文、摘要与通话信息"));
        player_->set_source(QString(), 0, QString());
        tr_text_->setText(QString());
        sum_text_->setText(QString());
        info_text_->setText(QString());
        restore_btn_->hide();
    }
}

void RecordingsView::load_detail(const std::string& rec_id) {
    if (!ctrl_) return;
    RecordingRow row;
    if (!ctrl_->recordings().get(rec_id, row)) return;
    selected_ = rec_id;
    loaded_detail_ = qs(rec_id);
    CallRecord rec;
    const bool has_rec = ctrl_->records().get(row.call_record_id, rec);
    const QString disp_num = qs(format_dial_display(row.number));
    const QString disp_name = row.contact_name.empty() ? disp_num : qs(row.contact_name);
    detail_title_->setText(disp_name + QStringLiteral(" · ") + disp_num);
    std::string acc = row.account_id;
    {
        sip::Account a;
        if (ctrl_->accounts().get(row.account_id, a) && !a.name.empty()) acc = a.name;
    }
    detail_sub_->setText(QCoreApplication::translate("calldesk", "录音编号 ") + qs(row.id) + QStringLiteral(" · ") +
                         fmt_datetime(row.started_at) + QStringLiteral(" · ") + dir_label(row.direction) +
                         QStringLiteral(" · ") + qs(acc));
    if (row.transcript_status == "done")
        set_chip(detail_chip_, QCoreApplication::translate("calldesk", "已转写"), "green");
    else if (row.transcript_status == "pending" || row.transcript_status == "processing")
        set_chip(detail_chip_, QCoreApplication::translate("calldesk", "转写中"), "amber");
    else if (row.transcript_status == "failed")
        set_chip(detail_chip_, QCoreApplication::translate("calldesk", "转写失败"), "red");
    else
        set_chip(detail_chip_, QCoreApplication::translate("calldesk", "未转写"), "gray");

    QString note = QCoreApplication::translate("calldesk", "双声道混音 · 已降噪 · WAV 16kHz · ") + fmt_size(row.size_bytes);
    if (row.retention_until > 0)
        note += QCoreApplication::translate("calldesk", " · 保留至 ") + fmt_date(row.retention_until);
    else
        note += QCoreApplication::translate("calldesk", " · 长期保存");
    player_->set_source(qs(row.file_path), row.duration_sec, note);

    current_tr_ = Transcript();
    has_transcript_ = ctrl_->transcripts().load(row.id, current_tr_);
    render_transcript();

    // 摘要
    QString sum_html;
    if (has_transcript_) {
        const TranscriptSummary& s = current_tr_.summary;
        const bool has_sum = !s.intent.empty() || !s.sentiment.empty() || !s.key_points.empty() ||
                             !s.follow_ups.empty() || !s.work_orders.empty();
        if (has_sum) {
            sum_html += QStringLiteral("<p>");
            if (!s.intent.empty())
                sum_html += QStringLiteral("<span style='background:#EAF1FF; color:#1F53C9; font-size:11px; "
                                           "font-weight:600;'>&nbsp;意图：%1&nbsp;</span>&nbsp; ")
                                .arg(qs(s.intent).toHtmlEscaped());
            if (!s.sentiment.empty()) {
                QString snt = qs(s.sentiment).toHtmlEscaped();
                if (!s.sentiment_end.empty()) snt += QStringLiteral(" → ") + qs(s.sentiment_end).toHtmlEscaped();
                sum_html += QCoreApplication::translate("calldesk", "<span style='background:#FFF4DF; color:#9A5B00; font-size:11px; "
                               "font-weight:600;'>&nbsp;情绪：%1&nbsp;</span>&nbsp; ")
                                .arg(snt);
            }
            for (const auto& w : s.work_orders)
                sum_html += QStringLiteral("<span style='background:#E7F7EE; color:#0B7F3D; font-size:11px; "
                                           "font-weight:600;'>&nbsp;工单 %1&nbsp;</span>&nbsp; ")
                                .arg(qs(w).toHtmlEscaped());
            sum_html += QStringLiteral("</p>");
            auto section = [&](const QString& title, const std::vector<std::string>& items) {
                if (items.empty()) return;
                sum_html += QStringLiteral("<p style='margin-top:10px; margin-bottom:4px; font-size:12.5px; "
                                           "font-weight:600; color:#16233A'>%1</p><ul style='margin-top:0'>")
                                .arg(title);
                for (const auto& it : items)
                    sum_html += QStringLiteral("<li style='margin-bottom:4px; font-size:12.5px; color:#33455F'>") +
                                qs(it).toHtmlEscaped() + QStringLiteral("</li>");
                sum_html += QStringLiteral("</ul>");
            };
            section(QCoreApplication::translate("calldesk", "关键信息"), s.key_points);
            section(QCoreApplication::translate("calldesk", "处理结果与后续跟进"), s.follow_ups);
        }
    }
    sum_text_->setText(sum_html.isEmpty()
                           ? QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>暂无 AI 摘要（转写完成且 AI 服务生成摘要后显示）</p>")
                           : sum_html);

    // 通话信息
    const int64_t end_ms = has_rec && rec.ended_at > 0 ? rec.ended_at : row.started_at + row.duration_sec * 1000LL;
    QString tr_state;
    if (row.transcript_status == "done")
        tr_state = QCoreApplication::translate("calldesk", "已完成 · 说话人分离 %1 人").arg(current_tr_.speaker_count > 0 ? current_tr_.speaker_count : 2);
    else if (row.transcript_status == "pending" || row.transcript_status == "processing")
        tr_state = QCoreApplication::translate("calldesk", "转写中");
    else if (row.transcript_status == "failed")
        tr_state = QCoreApplication::translate("calldesk", "转写失败");
    else
        tr_state = QCoreApplication::translate("calldesk", "未转写");
    QString info = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0'>");
    info += kv(QCoreApplication::translate("calldesk", "通话方向"), dir_label(row.direction) + QStringLiteral("（") + qs(acc) + QStringLiteral("）"));
    info += kv(QCoreApplication::translate("calldesk", "坐席 / 分机"), has_rec && !rec.agent_ext.empty() ? qs(rec.agent_ext) : QStringLiteral("8001"));
    info += kv(QCoreApplication::translate("calldesk", "开始时间"), fmt_datetime(row.started_at));
    info += kv(QCoreApplication::translate("calldesk", "结束时间"), fmt_datetime(end_ms));
    {
        QString dur = dur_sec(row.duration_sec);
        if (has_rec && rec.ai_duration_sec > 0)
            dur += QCoreApplication::translate("calldesk", "（其中 AI 接待 %1）").arg(dur_sec(rec.ai_duration_sec));
        info += kv(QCoreApplication::translate("calldesk", "通话时长"), dur);
    }
    info += kv(QCoreApplication::translate("calldesk", "语音编码"), has_rec && !rec.codec.empty() ? qs(rec.codec) : QStringLiteral("PCMA"));
    {
        QString ai_txt = row.ai_involved ? QCoreApplication::translate("calldesk", "是") : QCoreApplication::translate("calldesk", "否");
        if (has_rec && rec.transfer_target.size()) ai_txt += QCoreApplication::translate("calldesk", " · 已转接至 ") + qs(rec.transfer_target);
        info += kv(QCoreApplication::translate("calldesk", "AI 参与"), ai_txt);
    }
    info += kv(QCoreApplication::translate("calldesk", "录音文件"),
               QStringLiteral("<span style='font-family:Menlo,monospace'>%1</span> · %2")
                   .arg(qs(row.file_name).toHtmlEscaped(), fmt_size(row.size_bytes)));
    info += kv(QCoreApplication::translate("calldesk", "转写状态"), tr_state);
    info += kv(QCoreApplication::translate("calldesk", "留存策略"),
               row.retention_until > 0 ? QCoreApplication::translate("calldesk", "保留至 ") + fmt_date(row.retention_until) + QCoreApplication::translate("calldesk", " · 到期自动删除")
                                       : QCoreApplication::translate("calldesk", "长期保存"));
    info += QStringLiteral("</table>");
    info_text_->setText(info);

    restore_btn_->setVisible(row.deleted_at > 0 || filters_.trash);
}

void RecordingsView::render_transcript() {
    if (!ctrl_) return;
    if (!has_transcript_ || current_tr_.segments.empty()) {
        tr_text_->setText(QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>暂无转写内容</p>"));
        set_chip(tr_hits_, QCoreApplication::translate("calldesk", "未转写"), "gray");
        tr_note_->setText(QCoreApplication::translate("calldesk", "转写由 AI 服务自动生成"));
        return;
    }
    const QString kw = tr_search_ ? tr_search_->text().trimmed() : QString();
    const bool mask = ctrl_->settings().get_bool("recording.mask_sensitive", true);
    int hits = 0;
    QString html;
    for (const auto& s : current_tr_.segments) {
        const std::string masked = mask ? mask_sensitive_text(s.text) : s.text;
        if (!kw.isEmpty() && tr_search_ && tr_search_->hasFocus()) hits += count_keyword_hits(masked, ss(kw));
        else if (!kw.isEmpty()) hits += count_keyword_hits(masked, ss(kw));
        const bool ai = s.speaker == "ai";
        const bool agent = s.speaker == "agent";
        const QString tag = ai ? QStringLiteral("AI") : (agent ? QCoreApplication::translate("calldesk", "人工") : QCoreApplication::translate("calldesk", "客户"));
        const QString bg = ai ? QStringLiteral("#F0ECFF") : (agent ? QStringLiteral("#EAF1FF") : QStringLiteral("#F0F3F8"));
        const QString fg = ai ? QStringLiteral("#5338D6") : (agent ? QStringLiteral("#1F53C9") : QStringLiteral("#5A6B83"));
        QString text = qs(masked).toHtmlEscaped();
        if (!kw.isEmpty()) text = highlight_kw(text, kw.toHtmlEscaped());
        html += QStringLiteral(
                    "<table width='100%' cellspacing='0' cellpadding='0' style='margin-bottom:9px'><tr>"
                    "<td width='48' valign='top'><span style='background:%1; color:%2; font-size:10.5px; "
                    "font-weight:600; padding:2px 6px;'>%3</span></td>"
                    "<td valign='top'><span style='color:#8B99AD; font-size:11px;'>%4</span>&nbsp;&nbsp;"
                    "<span style='font-size:12.5px; color:#16233A;'>%5</span></td></tr></table>")
                    .arg(bg, fg, tag, ts_mmss(s.t), text);
    }
    tr_text_->setText(html);
    if (kw.isEmpty()) {
        set_chip(tr_hits_, QCoreApplication::translate("calldesk", "共 %1 段").arg(current_tr_.segments.size()), "gray");
    } else if (hits > 0) {
        set_chip(tr_hits_, QCoreApplication::translate("calldesk", "命中 %1 处").arg(hits), "green");
    } else {
        set_chip(tr_hits_, QCoreApplication::translate("calldesk", "无匹配"), "red");
    }
    RecordingRow row;
    if (!selected_.empty() && ctrl_->recordings().get(selected_, row)) {
        QString note = QCoreApplication::translate("calldesk", "转写由 AI 服务自动生成");
        if (row.retention_until > 0)
            note += QCoreApplication::translate("calldesk", " · 保留至 ") + fmt_date(row.retention_until) + QCoreApplication::translate("calldesk", " · 到期自动删除");
        else
            note += QCoreApplication::translate("calldesk", " · 长期保存");
        tr_note_->setText(note);
    }
}

void RecordingsView::refresh() {
    if (!ctrl_) return;
    update_stats();
    reload_list();
    if (trash_btn_) trash_btn_->setText(filters_.trash ? QCoreApplication::translate("calldesk", "← 返回列表") : QCoreApplication::translate("calldesk", "回收站"));
}

}  // namespace calldesk::ui
