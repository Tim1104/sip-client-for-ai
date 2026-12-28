// SPDX-License-Identifier: GPL-3.0-or-later
// 通话详情抽屉：记录头、录音播放器（倍速/拖动）、转写全文 / AI 摘要 / 客户资料、下载/导出/诊断/复制
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "app/app_controller.h"
#include "core/format.h"
#include "diagnostics/diag_log.h"
#include "ui/ui_helpers_qt.h"
#include "ui/ui_kit_qt.h"
#include "ui/views_qt.h"

namespace calldesk::ui {

// ---------------- PlayerWidget ----------------

PlayerWidget::PlayerWidget(QWidget* parent) : QWidget(parent) {
    player_ = new QMediaPlayer(this);
    audio_ = new QAudioOutput(this);
    audio_->setVolume(0.8f);
    player_->setAudioOutput(audio_);

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);

    auto* top = new QHBoxLayout();
    top->setSpacing(10);
    play_btn_ = new QPushButton(QStringLiteral("▶"), this);
    play_btn_->setObjectName("playBtn");
    play_btn_->setFixedSize(40, 40);
    play_btn_->setCursor(Qt::PointingHandCursor);
    play_btn_->setFocusPolicy(Qt::NoFocus);
    play_btn_->setEnabled(false);
    top->addWidget(play_btn_);
    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setRange(0, 1000);
    slider_->setValue(0);
    slider_->setFocusPolicy(Qt::NoFocus);
    top->addWidget(slider_, 1);
    cur_ = label(QStringLiteral("0:00"), 11.5, 600, "#33455F", this);
    total_ = label(QStringLiteral("/ 0:00"), 11.5, 400, "#8B99AD", this);
    top->addWidget(cur_);
    top->addWidget(total_);
    v->addLayout(top);

    auto* foot = new QHBoxLayout();
    foot->setSpacing(8);
    note_label_ = label(QString(), 11, 400, "#8B99AD", this);
    note_label_->setWordWrap(true);
    foot->addWidget(note_label_, 1);
    speed_ = new QComboBox(this);
    speed_->addItem(QStringLiteral("0.75×"), 0.75);
    speed_->addItem(QStringLiteral("1×"), 1.0);
    speed_->addItem(QStringLiteral("1.5×"), 1.5);
    speed_->addItem(QStringLiteral("2×"), 2.0);
    speed_->setCurrentIndex(1);
    speed_->setFixedWidth(78);
    foot->addWidget(speed_, 0, Qt::AlignTop);
    v->addLayout(foot);

    connect(play_btn_, &QPushButton::clicked, this, [this]() { toggle_play(); });
    connect(slider_, &QSlider::sliderMoved, this, [this](int v) {
        if (loading_ || !player_) return;
        player_->setPosition(v);
        cur_->setText(dur_ms(v));
    });
    connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 pos) {
        if (loading_) return;
        if (slider_ && !slider_->isSliderDown()) slider_->setValue(static_cast<int>(pos));
        if (cur_) cur_->setText(dur_ms(pos));
    });
    connect(player_, &QMediaPlayer::durationChanged, this, [this](qint64 d) {
        if (loading_ || d <= 0) return;
        duration_ms_ = static_cast<int>(d);
        if (slider_) slider_->setRange(0, duration_ms_);
        if (total_) total_->setText(QStringLiteral("/ ") + dur_ms(duration_ms_));
    });
    connect(player_, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState st) {
        if (play_btn_ && play_btn_->isEnabled())
            play_btn_->setText(st == QMediaPlayer::PlayingState ? QStringLiteral("⏸") : QStringLiteral("▶"));
    });
    connect(speed_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (player_) player_->setPlaybackRate(speed_->currentData().toDouble());
    });
    connect(player_, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString& err) {
        if (path_.isEmpty()) return;
        note_label_->setText(QCoreApplication::translate("calldesk", "无法播放录音：") + err);
        play_btn_->setText(QStringLiteral("▶"));
    });
}

void PlayerWidget::set_note(const QString& note) {
    note_ = note;
    if (note_label_) note_label_->setText(note);
}

void PlayerWidget::set_source(const QString& path, int duration_sec, const QString& note) {
    set_note(note);
    if (duration_sec > 0) {
        duration_ms_ = duration_sec * 1000;
        if (total_ && (path_.isEmpty() || player_->duration() <= 0))
            total_->setText(QStringLiteral("/ ") + dur_sec(duration_sec));
    }
    if (path == path_ && !path.isEmpty()) return;
    path_ = path;
    loading_ = true;
    if (player_) {
        player_->stop();
        player_->setSource(QUrl());
    }
    if (slider_) {
        slider_->setRange(0, qMax(1, duration_ms_));
        slider_->setValue(0);
    }
    if (cur_) cur_->setText(QStringLiteral("0:00"));
    if (play_btn_) play_btn_->setText(QStringLiteral("▶"));
    if (path_.isEmpty() || !QFile::exists(path_)) {
        if (play_btn_) play_btn_->setEnabled(false);
        if (!path_.isEmpty()) set_note(QCoreApplication::translate("calldesk", "录音文件不存在或已被清理"));
        loading_ = false;
        return;
    }
    player_->setSource(QUrl::fromLocalFile(path_));
    player_->setPlaybackRate(speed_->currentData().toDouble());
    if (play_btn_) play_btn_->setEnabled(true);
    loading_ = false;
}

void PlayerWidget::stop() {
    if (player_) player_->stop();
    if (play_btn_) play_btn_->setText(QStringLiteral("▶"));
}

void PlayerWidget::toggle_play() {
    if (!player_ || path_.isEmpty() || !QFile::exists(path_)) return;
    if (player_->playbackState() == QMediaPlayer::PlayingState)
        player_->pause();
    else
        player_->play();
}

void PlayerWidget::sync_position() {
    if (!player_) return;
    if (slider_) slider_->setValue(static_cast<int>(player_->position()));
    if (cur_) cur_->setText(dur_ms(player_->position()));
}

// ---------------- RecordDrawer ----------------

namespace {

QString esc_html(const QString& s) { return s.toHtmlEscaped(); }

QString build_transcript_html(const Transcript& t, bool mask) {
    if (t.segments.empty()) return QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>暂无转写内容</p>");
    QString html;
    for (const auto& s : t.segments) {
        const std::string raw = mask ? mask_sensitive_text(s.text) : s.text;
        const bool ai = s.speaker == "ai";
        const bool agent = s.speaker == "agent";
        const QString tag = ai ? QStringLiteral("AI") : (agent ? QCoreApplication::translate("calldesk", "人工") : QCoreApplication::translate("calldesk", "客户"));
        const QString bg = ai ? QStringLiteral("#F0ECFF") : (agent ? QStringLiteral("#EAF1FF") : QStringLiteral("#F0F3F8"));
        const QString fg = ai ? QStringLiteral("#5338D6") : (agent ? QStringLiteral("#1F53C9") : QStringLiteral("#5A6B83"));
        html += QStringLiteral(
                    "<table width='100%' cellspacing='0' cellpadding='0' style='margin-bottom:9px'><tr>"
                    "<td width='48' valign='top'><span style='background:%1; color:%2; font-size:10.5px; "
                    "font-weight:600; padding:2px 6px;'>%3</span></td>"
                    "<td valign='top'><span style='color:#8B99AD; font-size:11px;'>%4</span>&nbsp;&nbsp;"
                    "<span style='font-size:12.5px; color:#16233A;'>%5</span></td></tr></table>")
                    .arg(bg, fg, tag, ts_mmss(s.t), esc_html(qs(raw)));
    }
    return html;
}

QString kv_row(const QString& k, const QString& v) {
    return QStringLiteral(
               "<tr><td width='92' valign='top' style='color:#8B99AD; font-size:11.5px; padding:5px 0'>%1</td>"
               "<td valign='top' style='color:#16233A; font-size:12.5px; font-weight:500; padding:5px 0'>%2</td></tr>")
        .arg(esc_html(k), v);
}

}  // namespace

RecordDrawer::RecordDrawer(AppController* ctrl, UiHost* host, QWidget* parent)
    : QWidget(parent), ctrl_(ctrl), host_(host) {
    setObjectName("drawerPanel");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    // 头部
    auto* head = new QWidget(this);
    auto* hh = new QHBoxLayout(head);
    hh->setContentsMargins(18, 16, 12, 12);
    hh->setSpacing(10);
    avatar_ = new Avatar(QCoreApplication::translate("calldesk", "客"), 42, head);
    hh->addWidget(avatar_);
    auto* hv = new QVBoxLayout();
    hv->setContentsMargins(0, 0, 0, 0);
    hv->setSpacing(3);
    auto* nh = new QHBoxLayout();
    nh->setContentsMargins(0, 0, 0, 0);
    nh->setSpacing(6);
    name_ = label(QString(), 15, 600, "#16233A", head);
    chip_ = chip(QStringLiteral("—"), "gray", head);
    nh->addWidget(name_);
    nh->addWidget(chip_);
    nh->addStretch(1);
    hv->addLayout(nh);
    meta_ = label(QString(), 11.5, 400, "#7B8BA3", head);
    hv->addWidget(meta_);
    hh->addLayout(hv, 1);
    auto* close_btn = icon_btn(QStringLiteral("✕"), QCoreApplication::translate("calldesk", "关闭详情"), head);
    close_btn->setFocusPolicy(Qt::NoFocus);
    hh->addWidget(close_btn, 0, Qt::AlignTop);
    v->addWidget(head);
    v->addWidget(hline(this));

    // 主体
    auto* body = new QWidget(this);
    auto* bv = new QVBoxLayout(body);
    bv->setContentsMargins(18, 12, 18, 8);
    bv->setSpacing(10);
    player_ = new PlayerWidget(body);
    bv->addWidget(player_);

    auto* tw = new QFrame(body);
    tw->setProperty("segwrap", true);
    auto* th = new QHBoxLayout(tw);
    th->setContentsMargins(3, 3, 3, 3);
    th->setSpacing(3);
    tab_tr_ = btn(QCoreApplication::translate("calldesk", "转写全文"), "tab", tw);
    tab_sum_ = btn(QCoreApplication::translate("calldesk", "AI 摘要"), "tab", tw);
    tab_cust_ = btn(QCoreApplication::translate("calldesk", "客户资料"), "tab", tw);
    for (auto* t : {tab_tr_, tab_sum_, tab_cust_}) {
        t->setCheckable(true);
        t->setAutoExclusive(true);
        t->setFocusPolicy(Qt::NoFocus);
        t->setFixedHeight(30);
        th->addWidget(t);
    }
    th->addStretch(1);
    bv->addWidget(tw, 0, Qt::AlignLeft);

    panes_ = new QStackedWidget(body);
    auto make_page = [&](QLabel*& out) {
        auto* area = new QScrollArea(panes_);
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
        panes_->addWidget(area);
    };
    make_page(tr_box_);
    make_page(sum_box_);
    make_page(cust_box_);
    bv->addWidget(panes_, 1);

    auto* foot_note = label(QCoreApplication::translate("calldesk", "转写与摘要由 AI 服务生成 · 已按留存策略保存"), 11, 400, "#8B99AD", body);
    foot_note->setAlignment(Qt::AlignCenter);
    bv->addWidget(foot_note);
    v->addWidget(body, 1);

    // 底部操作
    auto* foot = new QWidget(this);
    auto* fh = new QHBoxLayout(foot);
    fh->setContentsMargins(14, 8, 14, 14);
    fh->setSpacing(6);
    btn_download_ = btn(QCoreApplication::translate("calldesk", "下载录音"), "ghost", foot);
    btn_export_ = btn(QCoreApplication::translate("calldesk", "导出转写"), "ghost", foot);
    btn_diag_ = btn(QCoreApplication::translate("calldesk", "诊断日志"), "ghost", foot);
    btn_copy_ = btn(QCoreApplication::translate("calldesk", "复制摘要"), "primary", foot);
    for (auto* b : {btn_download_, btn_export_, btn_diag_, btn_copy_}) {
        b->setFixedHeight(32);
        b->setFocusPolicy(Qt::NoFocus);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        fh->addWidget(b);
    }
    v->addWidget(foot);
    hide();

    connect(close_btn, &QPushButton::clicked, this, [this]() { close_drawer(); });
    connect(tab_tr_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(0); });
    connect(tab_sum_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(1); });
    connect(tab_cust_, &QPushButton::clicked, this, [this]() { panes_->setCurrentIndex(2); });

    connect(btn_download_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || record_id_.isEmpty()) return;
        CallRecord rec;
        if (!ctrl_->records().get(ss(record_id_), rec) || rec.recording_id.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "该通话没有录音文件"), true);
            return;
        }
        RecordingRow row;
        if (!ctrl_->recordings().get(rec.recording_id, row) || !QFile::exists(qs(row.file_path))) {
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

    connect(btn_export_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || record_id_.isEmpty()) return;
        Transcript ts;
        if (!ctrl_->transcripts().load_by_call_record(ss(record_id_), ts) || ts.segments.empty()) {
            host_->toast(QCoreApplication::translate("calldesk", "该通话暂无转写内容"), true);
            return;
        }
        const QString base = QDir::homePath() + QCoreApplication::translate("calldesk", "/转写-") + record_id_;
        QString selected_filter;
        QString target = QFileDialog::getSaveFileName(
            this, QCoreApplication::translate("calldesk", "导出转写"), base + QStringLiteral(".txt"),
            QCoreApplication::translate("calldesk", "文本文件 (*.txt);;SRT 字幕 (*.srt)"), &selected_filter);
        if (target.isEmpty()) return;
        const bool srt_filter = selected_filter.contains(QStringLiteral("*.srt"));
        bool srt = target.endsWith(QStringLiteral(".srt"), Qt::CaseInsensitive);
        if (srt_filter && !srt && !target.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive)) {
            target += QStringLiteral(".srt");
            srt = true;
        }
        const bool mask = ctrl_->settings().get_bool("recording.mask_sensitive", true);
        const std::string out =
            srt ? format_transcript_srt(ts, mask)
                : format_transcript_txt(ts, QCoreApplication::translate("calldesk", "通话记录 %1 转写").arg(record_id_).toStdString(), mask);
        QFile f(target);
        if (!f.open(QIODevice::WriteOnly)) {
            host_->toast(QCoreApplication::translate("calldesk", "导出失败：%1").arg(f.errorString()), true);
            return;
        }
        f.write(QByteArray::fromStdString(out));
        f.close();
        host_->toast(srt ? QCoreApplication::translate("calldesk", "转写字幕已导出为 SRT：%1").arg(target)
                         : QCoreApplication::translate("calldesk", "转写文本已导出为 TXT：%1").arg(target));
    });

    connect(btn_diag_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || record_id_.isEmpty()) return;
        const diagnostics::DiagConfig cfg = ctrl_->diag().config();
        if (!cfg.sip_on && !cfg.debug_on) {
            host_->toast(QCoreApplication::translate("calldesk", "未开启日志采集：请先在 设置 → 日志与诊断 开启 SIP UDP 通讯日志或调试日志"), true);
            return;
        }
        CallRecord rec;
        if (!ctrl_->records().get(ss(record_id_), rec)) return;
        const int64_t now = QDateTime::currentMSecsSinceEpoch();
        diagnostics::BundleRequest req;
        req.reason = "call";
        req.single_call = true;
        req.now_ms = now;
        req.from_ms = (rec.started_at > 30000 ? rec.started_at - 30000 : 0);
        req.to_ms = (rec.ended_at > 0 ? rec.ended_at : now) + 120000;
        req.call_id = rec.call_id;
        req.record_id = rec.id;
        req.number = rec.number;
        req.sysinfo = collect_sysinfo(*ctrl_);
        const bool mask = ctrl_->settings().get_bool("recording.mask_sensitive", true);
        Transcript ts;
        if (ctrl_->transcripts().load_by_call_record(rec.id, ts)) {
            req.transcript_text = format_transcript_txt(ts, QCoreApplication::translate("calldesk", "通话记录 %1 转写").arg(qs(rec.id)).toStdString(), mask);
            req.transcript_segments = static_cast<int>(ts.segments.size());
        }
        const diagnostics::BundleResult res = ctrl_->export_diag_bundle(req);
        if (res.ok) {
            host_->toast(QCoreApplication::translate("calldesk", "已导出该通通话诊断日志：%1（SIP 报文 %2 条 · AI 通讯 %3 条 · 转写 %4 段）")
                             .arg(qs(res.zip_name))
                             .arg(res.pcap_packets)
                             .arg(res.ai_events)
                             .arg(req.transcript_segments));
        } else {
            host_->toast(QCoreApplication::translate("calldesk", "导出诊断日志失败：%1")
                             .arg(res.error.empty() ? QCoreApplication::translate("calldesk", "写入文件失败") : qs(res.error)),
                         true);
        }
    });

    connect(btn_copy_, &QPushButton::clicked, this, [this]() {
        if (!ctrl_ || record_id_.isEmpty()) return;
        Transcript ts;
        if (!ctrl_->transcripts().load_by_call_record(ss(record_id_), ts)) {
            host_->toast(QCoreApplication::translate("calldesk", "该通话暂无 AI 摘要可复制"), true);
            return;
        }
        const TranscriptSummary& s = ts.summary;
        QString text;
        if (!s.intent.empty()) text += QCoreApplication::translate("calldesk", "意图：") + qs(s.intent) + QStringLiteral("\n");
        if (!s.sentiment.empty()) {
            text += QCoreApplication::translate("calldesk", "情绪：") + qs(s.sentiment);
            if (!s.sentiment_end.empty()) text += QStringLiteral(" → ") + qs(s.sentiment_end);
            text += QStringLiteral("\n");
        }
        if (!s.work_orders.empty()) {
            text += QCoreApplication::translate("calldesk", "工单：");
            for (size_t i = 0; i < s.work_orders.size(); ++i)
                text += (i ? QStringLiteral("、") : QString()) + qs(s.work_orders[i]);
            text += QStringLiteral("\n");
        }
        if (!s.key_points.empty()) {
            text += QCoreApplication::translate("calldesk", "关键信息：\n");
            for (const auto& k : s.key_points) text += QStringLiteral("- ") + qs(k) + QStringLiteral("\n");
        }
        if (!s.follow_ups.empty()) {
            text += QCoreApplication::translate("calldesk", "建议后续动作：\n");
            for (const auto& k : s.follow_ups) text += QStringLiteral("- ") + qs(k) + QStringLiteral("\n");
        }
        if (text.isEmpty()) {
            host_->toast(QCoreApplication::translate("calldesk", "该通话暂无 AI 摘要可复制"), true);
            return;
        }
        if (QClipboard* cb = QGuiApplication::clipboard()) cb->setText(text);
        host_->toast(QCoreApplication::translate("calldesk", "已复制 AI 摘要到剪贴板"));
    });
}

void RecordDrawer::open_record(const QString& record_id) {
    record_id_ = record_id;
    open_ = true;
    if (panes_) panes_->setCurrentIndex(0);
    if (tab_tr_) tab_tr_->setChecked(true);
    load();
    show();
    raise();
}

void RecordDrawer::close_drawer() {
    open_ = false;
    record_id_.clear();
    if (player_) player_->stop();
    hide();
}

void RecordDrawer::refresh() {
    if (open_ && !record_id_.isEmpty()) load();
}

void RecordDrawer::load() {
    if (!ctrl_ || record_id_.isEmpty()) return;
    CallRecord rec;
    if (!ctrl_->records().get(ss(record_id_), rec)) {
        close_drawer();
        return;
    }
    const QString disp_num = qs(format_dial_display(rec.number));
    const QString disp_name = rec.contact_name.empty() ? disp_num : qs(rec.contact_name);
    name_->setText(disp_name);
    avatar_->set_text(initials_of(rec.contact_name, rec.number));
    const auto colors = avatar_colors(rec.contact_name.empty() ? rec.number : rec.contact_name);
    avatar_->set_colors(colors.first, colors.second);
    if (rec.transcript_status == "done")
        set_chip(chip_, QCoreApplication::translate("calldesk", "已转写"), "purple");
    else if (rec.transcript_status == "pending" || rec.transcript_status == "processing")
        set_chip(chip_, QCoreApplication::translate("calldesk", "转写中"), "amber");
    else if (rec.transcript_status == "failed")
        set_chip(chip_, QCoreApplication::translate("calldesk", "转写失败"), "red");
    else if (!rec.recording_id.empty())
        set_chip(chip_, QCoreApplication::translate("calldesk", "录音"), "blue");
    else
        set_chip(chip_, result_label(rec.result), result_chip_kind(rec.result));
    meta_->setText(disp_num + QStringLiteral(" · ") + fmt_datetime(rec.started_at) + QCoreApplication::translate("calldesk", " · 时长 ") +
                   dur_sec(rec.duration_sec));

    // 录音
    RecordingRow row;
    const bool has_rec = !rec.recording_id.empty() && ctrl_->recordings().get(rec.recording_id, row);
    if (has_rec) {
        QString note = QCoreApplication::translate("calldesk", "录音已本地留存");
        if (row.retention_until > 0)
            note += QCoreApplication::translate("calldesk", " · 保留至 ") + fmt_date(row.retention_until);
        else
            note += QCoreApplication::translate("calldesk", " · 长期保存");
        const int dur = rec.duration_sec > 0 ? rec.duration_sec : row.duration_sec;
        player_->set_source(qs(row.file_path), dur, note);
        btn_download_->setEnabled(QFile::exists(qs(row.file_path)));
    } else {
        player_->set_source(QString(), rec.duration_sec, QCoreApplication::translate("calldesk", "未产生录音 · 仅记录通话信息"));
        btn_download_->setEnabled(false);
    }

    // 转写与摘要
    Transcript ts;
    bool has_tr = ctrl_->transcripts().load_by_call_record(rec.id, ts);
    if (!has_tr && has_rec && !row.id.empty()) has_tr = ctrl_->transcripts().load(row.id, ts);
    const bool mask = ctrl_->settings().get_bool("recording.mask_sensitive", true);
    tr_box_->setText(has_tr ? build_transcript_html(ts, mask)
                            : QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>暂无转写内容</p>"));

    // 摘要
    QString sum_html;
    if (has_tr) {
        const TranscriptSummary& s = ts.summary;
        const bool has_sum = !s.intent.empty() || !s.sentiment.empty() || !s.key_points.empty() ||
                             !s.follow_ups.empty() || !s.work_orders.empty();
        if (has_sum) {
            sum_html += QStringLiteral("<p>");
            if (!s.intent.empty())
                sum_html += QCoreApplication::translate("calldesk", "<span style='background:#EAF1FF; color:#1F53C9; font-size:11px; "
                               "font-weight:600;'>&nbsp;意图：%1&nbsp;</span>&nbsp; ")
                                .arg(esc_html(qs(s.intent)));
            if (!s.sentiment.empty()) {
                QString snt = esc_html(qs(s.sentiment));
                if (!s.sentiment_end.empty()) snt += QStringLiteral(" → ") + esc_html(qs(s.sentiment_end));
                sum_html += QCoreApplication::translate("calldesk", "<span style='background:#FFF4DF; color:#9A5B00; font-size:11px; "
                               "font-weight:600;'>&nbsp;情绪：%1&nbsp;</span>&nbsp; ")
                                .arg(snt);
            }
            for (const auto& w : s.work_orders)
                sum_html += QCoreApplication::translate("calldesk", "<span style='background:#E7F7EE; color:#0B7F3D; font-size:11px; "
                               "font-weight:600;'>&nbsp;工单 %1&nbsp;</span>&nbsp; ")
                                .arg(esc_html(qs(w)));
            sum_html += QStringLiteral("</p>");
            auto section = [&](const QString& title, const std::vector<std::string>& items) {
                if (items.empty()) return;
                sum_html += QStringLiteral("<p style='margin-top:10px; margin-bottom:4px; font-size:12.5px; "
                                           "font-weight:600; color:#16233A'>%1</p><ul style='margin-top:0'>")
                                .arg(title);
                for (const auto& it : items)
                    sum_html += QStringLiteral("<li style='margin-bottom:4px; font-size:12.5px; color:#33455F'>") +
                                esc_html(qs(it)) + QStringLiteral("</li>");
                sum_html += QStringLiteral("</ul>");
            };
            section(QCoreApplication::translate("calldesk", "关键信息"), s.key_points);
            section(QCoreApplication::translate("calldesk", "建议后续动作"), s.follow_ups);
        }
    }
    if (sum_html.isEmpty())
        sum_box_->setText(QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>暂无 AI 摘要（转写完成且 AI 服务生成摘要后显示）</p>"));
    else
        sum_box_->setText(sum_html);

    // 客户资料
    Contact c;
    bool has_c = !rec.contact_id.empty() && ctrl_->contacts().get(rec.contact_id, c);
    if (!has_c) has_c = ctrl_->contacts().find_by_number(rec.number, c);
    if (has_c) {
        QString tags;
        for (size_t i = 0; i < c.tags.size(); ++i) tags += (i ? QStringLiteral("、") : QString()) + qs(c.tags[i]);
        QString html = QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0'>");
        html += kv_row(QCoreApplication::translate("calldesk", "客户姓名"), esc_html(qs(c.name)));
        if (!c.label.empty()) html += kv_row(QCoreApplication::translate("calldesk", "客户类型"), esc_html(qs(c.label)));
        if (!c.number.empty()) html += kv_row(QCoreApplication::translate("calldesk", "号码"), esc_html(qs(format_dial_display(c.number))));
        if (!c.company.empty()) html += kv_row(QCoreApplication::translate("calldesk", "公司"), esc_html(qs(c.company)));
        if (!c.title.empty()) html += kv_row(QCoreApplication::translate("calldesk", "职位"), esc_html(qs(c.title)));
        if (!tags.isEmpty()) html += kv_row(QCoreApplication::translate("calldesk", "标签"), esc_html(tags));
        if (c.ai_whitelist) html += kv_row(QCoreApplication::translate("calldesk", "AI 白名单"), QCoreApplication::translate("calldesk", "是"));
        if (!c.note.empty()) html += kv_row(QCoreApplication::translate("calldesk", "备注"), esc_html(qs(c.note)));
        html += kv_row(QCoreApplication::translate("calldesk", "客户编号"), QStringLiteral("<span style='font-family:Menlo,monospace'>%1</span>")
                                                   .arg(esc_html(qs(c.id))));
        const int prior = ctrl_->records().count_by_number(c.number);
        html += kv_row(QCoreApplication::translate("calldesk", "累计通话"), QCoreApplication::translate("calldesk", "%1 次").arg(prior));
        html += QStringLiteral("</table>");
        cust_box_->setText(html);
    } else {
        cust_box_->setText(QCoreApplication::translate("calldesk", "<p style='color:#8B99AD'>未关联联系人</p><p style='font-size:12.5px; "
                              "color:#5A6B83'>号码 %1 尚未保存到联系人，可在「联系人 → 新建联系人」中添加。</p>")
                               .arg(esc_html(disp_num)));
    }
}

}  // namespace calldesk::ui
