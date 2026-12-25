// SPDX-License-Identifier: GPL-3.0-or-later
// 各视图与浮层的声明（Qt Widgets 实现，视图文件为 *_qt.cpp）
#pragma once

#include <QList>
#include <QString>
#include <QWidget>
#include <cstdint>
#include <string>
#include <vector>

#include "core/json.h"
#include "sip/sip_types.h"
#include "transcription/transcript_store.h"

class QComboBox;
class QDateEdit;
class QGridLayout;
class QLabel;
class QLineEdit;
class QTableWidget;
class QMediaPlayer;
class QAudioOutput;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QVBoxLayout;

namespace calldesk {
class AppController;
struct CallSnapshot;
}  // namespace calldesk

namespace calldesk::ui {

class Avatar;
class Switch;

// 视图与主窗口之间的交互接口
class UiHost {
public:
    virtual ~UiHost() = default;
    virtual void toast(const QString& text, bool error = false) = 0;
    virtual void navigate(const QString& view) = 0;
    // account_id 为空表示使用默认外呼线路
    virtual void dial_number(const QString& number, const QString& account_id = QString()) = 0;
    virtual void open_record_drawer(const QString& record_id) = 0;
    virtual void show_transfer_layer() = 0;
    virtual void show_about() = 0;
    virtual void open_path(const QString& path) = 0;
    virtual void refresh_all() = 0;
};

// ---------------- 拨号工作台 ----------------
class DialerView : public QWidget {
public:
    DialerView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void on_text_edited(const QString& text);
    void append_key(const QString& k);
    void do_dial();
    void do_backspace();
    QString raw_number() const;

    AppController* ctrl_;
    UiHost* host_;
    QLineEdit* input_ = nullptr;
    QComboBox* account_ = nullptr;
    QLabel* reg_chip_ = nullptr;
    QPushButton* call_btn_ = nullptr;
    QLabel* stat_out_ = nullptr;
    QLabel* stat_rate_ = nullptr;
    QLabel* stat_avg_ = nullptr;
    QLabel* stat_date_ = nullptr;
    QWidget* recent_box_ = nullptr;
    bool formatting_ = false;
};

// ---------------- 通话中 ----------------
class CallView : public QWidget {
public:
    CallView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void rebuild_flow(const CallSnapshot& snap);
    void update_timer_and_status(const CallSnapshot& snap);
    void tick_voice_bars();
    double bar_display_ = 0.0;  // 声波条包络（0..1，快攻慢放）

    AppController* ctrl_;
    UiHost* host_;
    QStackedWidget* stack_ = nullptr;
    QLabel* empty_title_ = nullptr;
    // 左卡片
    QLabel* ai_chip_ = nullptr;
    QLabel* rec_chip_ = nullptr;
    Avatar* avatar_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* number_ = nullptr;
    QLabel* tag_dir_ = nullptr;
    QLabel* tag_prior_ = nullptr;
    QLabel* timer_ = nullptr;
    QLabel* status_ = nullptr;
    QWidget* bars_ = nullptr;
    QPushButton* btn_mute_ = nullptr;
    QPushButton* btn_hold_ = nullptr;
    QPushButton* btn_record_ = nullptr;
    QPushButton* btn_ai_ = nullptr;
    QLabel* meta_account_ = nullptr;
    QLabel* meta_codec_ = nullptr;
    QLabel* meta_callid_ = nullptr;
    // 右卡片
    QLabel* panel_title_ = nullptr;
    QLabel* panel_chip_ = nullptr;
    QLabel* latency_chip_ = nullptr;
    QWidget* offline_box_ = nullptr;
    QWidget* flow_box_ = nullptr;
    QScrollArea* flow_scroll_ = nullptr;
    QLabel* tts_status_ = nullptr;
    QPushButton* btn_barge_ = nullptr;
    int shown_segments_ = -1;
    bool shown_online_ = false;
    QString last_flow_signature_;
    QString tracked_call_id_;
    int64_t hold_started_ms_ = 0;
    int64_t held_accum_ms_ = 0;
    bool was_held_ = false;
};

// ---------------- 来电弹屏 ----------------
class IncomingPopup : public QWidget {
public:
    IncomingPopup(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    AppController* ctrl_;
    UiHost* host_;
    QLabel* title_ = nullptr;
    QLabel* ring_ = nullptr;
    Avatar* avatar_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* sub_ = nullptr;
    QLabel* ai_can_ = nullptr;
    QLabel* info1_ = nullptr;
    QLabel* info2_ = nullptr;
    QString current_call_id_;
};

// ---------------- 转接弹窗 ----------------
class TransferLayer : public QWidget {
public:
    TransferLayer(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();
    void open();

private:
    void rebuild_agents();
    void confirm();
    void set_blind(bool blind);
    AppController* ctrl_;
    UiHost* host_;
    bool blind_ = true;
    QPushButton* seg_blind_ = nullptr;
    QPushButton* seg_consult_ = nullptr;
    QLineEdit* input_ = nullptr;
    QLabel* hint_ = nullptr;
    QWidget* agents_box_ = nullptr;
    QWidget* consult_box_ = nullptr;
    QLabel* consult_status_ = nullptr;
    QPushButton* consult_complete_ = nullptr;
    QPushButton* consult_cancel_ = nullptr;
    QPushButton* confirm_btn_ = nullptr;
    QLabel* error_ = nullptr;
    bool consult_open_ = false;
};

// ---------------- 通话详情抽屉 ----------------
class PlayerWidget : public QWidget {
public:
    PlayerWidget(QWidget* parent = nullptr);
    void set_source(const QString& path, int duration_sec, const QString& note);
    void set_note(const QString& note);
    void stop();

private:
    void toggle_play();
    void sync_position();

    QString path_;
    int duration_ms_ = 0;
    QString note_;
    QMediaPlayer* player_ = nullptr;
    QAudioOutput* audio_ = nullptr;
    QPushButton* play_btn_ = nullptr;
    QSlider* slider_ = nullptr;
    QLabel* cur_ = nullptr;
    QLabel* total_ = nullptr;
    QLabel* note_label_ = nullptr;
    QComboBox* speed_ = nullptr;
    bool loading_ = false;
};

class RecordDrawer : public QWidget {
public:
    RecordDrawer(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void open_record(const QString& record_id);
    void refresh();
    bool is_open() const { return open_ && !record_id_.isEmpty(); }
    void close_drawer();
    void reload();

private:
    void load();
    AppController* ctrl_;
    UiHost* host_;
    QString record_id_;
    bool open_ = false;
    Avatar* avatar_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* chip_ = nullptr;
    QLabel* meta_ = nullptr;
    PlayerWidget* player_ = nullptr;
    QLabel* tr_box_ = nullptr;
    QLabel* sum_box_ = nullptr;
    QLabel* cust_box_ = nullptr;
    QStackedWidget* panes_ = nullptr;
    QPushButton* tab_tr_ = nullptr;
    QPushButton* tab_sum_ = nullptr;
    QPushButton* tab_cust_ = nullptr;
    QPushButton* btn_download_ = nullptr;
    QPushButton* btn_export_ = nullptr;
    QPushButton* btn_diag_ = nullptr;
    QPushButton* btn_copy_ = nullptr;
};

// ---------------- 通话记录 ----------------
class HistoryView : public QWidget {
public:
    HistoryView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void query_changed();
    void reload();
    void export_csv();
    void open_row(int row);

    AppController* ctrl_;
    UiHost* host_;
    QString filter_ = "all";
    QString search_;
    int range_ = 1;  // 0 今天 1 近7天 2 近30天 3 自定义
    int page_ = 1;
    int page_size_ = 50;
    int total_ = 0;
    QTableWidget* table_ = nullptr;
    QLabel* pager_info_ = nullptr;
    QPushButton* prev_ = nullptr;
    QPushButton* next_ = nullptr;
    QTimer* debounce_ = nullptr;
    QWidget* custom_range_ = nullptr;
    QDateEdit* from_date_ = nullptr;
    QDateEdit* to_date_ = nullptr;
    QList<QPushButton*> tabs_;
    QLineEdit* search_edit_ = nullptr;
    QString loaded_sig_;
};

// ---------------- 录音与转写 ----------------
class RecordingsView : public QWidget {
public:
    RecordingsView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    struct Filters {
        QString search;
        QString direction;
        QString transcript;
        int ai = -1;
        bool trash = false;
    };
    Filters filters_;
    void reload_list();
    void load_detail(const std::string& rec_id);
    void update_stats();
    void render_transcript();

    AppController* ctrl_;
    UiHost* host_;
    std::string selected_;
    Transcript current_tr_;
    bool has_transcript_ = false;
    QLabel* stat_month_ = nullptr;
    QLabel* stat_rate_ = nullptr;
    QLabel* stat_storage_ = nullptr;
    QLabel* stat_retention_ = nullptr;
    QWidget* list_box_ = nullptr;
    QLineEdit* search_edit_ = nullptr;
    QComboBox* dir_combo_ = nullptr;
    QComboBox* tr_combo_ = nullptr;
    QComboBox* ai_combo_ = nullptr;
    QPushButton* trash_btn_ = nullptr;
    QLabel* detail_title_ = nullptr;
    QLabel* detail_chip_ = nullptr;
    QLabel* detail_sub_ = nullptr;
    PlayerWidget* player_ = nullptr;
    QStackedWidget* panes_ = nullptr;
    QPushButton* tab_tr_ = nullptr;
    QPushButton* tab_sum_ = nullptr;
    QPushButton* tab_info_ = nullptr;
    QLineEdit* tr_search_ = nullptr;
    QLabel* tr_hits_ = nullptr;
    QLabel* tr_text_ = nullptr;
    QLabel* tr_note_ = nullptr;
    QLabel* sum_text_ = nullptr;
    QLabel* info_text_ = nullptr;
    QPushButton* restore_btn_ = nullptr;
    QString loaded_html_;
    QString loaded_list_sig_;
    QString loaded_detail_;
};

// ---------------- 联系人 ----------------
class ContactsView : public QWidget {
public:
    ContactsView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void reload();
    void show_contact(const std::string& id);
    void open_contact_dialog(const std::string& id, bool is_new);
    void import_csv();

    AppController* ctrl_;
    UiHost* host_;
    QString tab_ = "all";
    QString search_;
    std::string selected_id_;
    QWidget* list_box_ = nullptr;
    QStackedWidget* detail_ = nullptr;
    QTimer* debounce_ = nullptr;
    QLineEdit* search_edit_ = nullptr;
    QList<QPushButton*> tabs_;
    // 客户详情
    Avatar* cust_avatar_ = nullptr;
    QLabel* cust_name_ = nullptr;
    QLabel* cust_label_ = nullptr;
    QLabel* cust_white_ = nullptr;
    QLabel* cust_sub_ = nullptr;
    QLabel* cust_info_ = nullptr;
    QLabel* cust_recent_ = nullptr;
    QPushButton* cust_call_ = nullptr;
    // 同事详情
    Avatar* agent_avatar_ = nullptr;
    QLabel* agent_name_ = nullptr;
    QLabel* agent_state_chip_ = nullptr;
    QLabel* agent_sub_ = nullptr;
    QLabel* agent_grid_ = nullptr;
    Switch* handover_switch_ = nullptr;
    QLabel* handover_hint_ = nullptr;
    QPushButton* agent_call_ = nullptr;
    QLabel* empty_detail_ = nullptr;
    QString loaded_list_sig_;
    bool loading_detail_ = false;
};

// ---------------- 账号与线路 ----------------
class AccountsView : public QWidget {
public:
    AccountsView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void reload_list();
    void load_account(const std::string& id);
    void collect();
    void set_form_enabled(bool on);
    bool is_new() const { return editing_id_.empty(); }
    void start_new(const QString& type);
    void fill_form();
    void update_header_status();
    void apply_codec_label();
    void rebuild_codecs();
    int reg_state_of(const std::string& id) const;

    std::string selected_id_;
    std::string editing_id_;
    sip::Account edit_;
    std::vector<sip::Account> rows_;
    AppController* ctrl_;
    UiHost* host_;
    QWidget* list_box_ = nullptr;
    QLabel* count_label_ = nullptr;
    // 表单控件
    QLineEdit* f_name_ = nullptr;
    QComboBox* f_type_ = nullptr;
    QComboBox* f_display_ = nullptr;
    QComboBox* f_user_ = nullptr;
    QLineEdit* f_pass_ = nullptr;
    QComboBox* f_domain_ = nullptr;
    QLineEdit* f_server_ = nullptr;
    QComboBox* f_transport_ = nullptr;
    QComboBox* f_srtp_ = nullptr;
    QSpinBox* f_reg_ = nullptr;
    QSpinBox* f_keep_ = nullptr;
    QLineEdit* f_stun_ = nullptr;
    Switch* f_srv_on_ = nullptr;
    QLineEdit* f_srv_domain_ = nullptr;
    QComboBox* f_srv_mode_ = nullptr;
    Switch* f_ob_on_ = nullptr;
    QLineEdit* f_outbound_ = nullptr;
    QComboBox* f_ob_auth_ = nullptr;
    QComboBox* f_ob_media_ = nullptr;
    QWidget* f_ob_user_wrap_ = nullptr;
    QLineEdit* f_ob_user_ = nullptr;
    QComboBox* f_prefix_ = nullptr;
    QComboBox* f_conc_ = nullptr;
    Switch* f_auto_answer_ = nullptr;
    Switch* f_ai_auto_ = nullptr;
    Switch* f_enabled_ = nullptr;
    QLabel* f_title_ = nullptr;
    QLabel* f_type_chip_ = nullptr;
    QLabel* f_status_ = nullptr;
    QLabel* f_sub_ = nullptr;
    QLabel* f_codecs_ = nullptr;
    QWidget* codec_box_ = nullptr;
    QPushButton* btn_delete_ = nullptr;
    QPushButton* btn_default_ = nullptr;
    QPushButton* btn_test_ = nullptr;
    QPushButton* codec_up_ = nullptr;
    QPushButton* codec_down_ = nullptr;
    int codec_index_ = 0;
    bool loading_form_ = false;
    bool new_mode_ = false;
    QString loaded_sig_;
};

// ---------------- AI 接入 ----------------
class AiView : public QWidget {
public:
    AiView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void refresh_hero();
    void refresh_policy();
    void rebuild_handover_targets();
    bool save_connection(bool announce);
    void poll_test();
    void on_fallback_edited();
    void save_voice();
    AppController* ctrl_;
    UiHost* host_;
    // Hero
    QLabel* hero_title_ = nullptr;
    QLabel* hero_chip_ = nullptr;
    QLabel* hero_sub_ = nullptr;
    QPushButton* btn_test_ = nullptr;
    QLabel* kpi_conn_ = nullptr;
    QLabel* kpi_sess_ = nullptr;
    QLabel* kpi_lat_ = nullptr;
    QLabel* kv_endpoint_ = nullptr;
    QLabel* kv_agent_ = nullptr;
    QLabel* kv_auth_ = nullptr;
    QLabel* kv_lifecycle_ = nullptr;
    QLabel* kv_reconnect_ = nullptr;
    QLabel* kv_audio_ = nullptr;
    bool test_toast_pending_ = false;
    // 自动策略
    Switch* sw_auto_answer_ = nullptr;
    Switch* sw_allow_takeover_ = nullptr;
    Switch* sw_timeout_ = nullptr;
    Switch* sw_pause_hold_ = nullptr;
    QComboBox* handover_target_ = nullptr;
    QLineEdit* fallback_ = nullptr;
    QList<QPushButton*> triggers_;
    Switch* sw_prompt_ = nullptr;
    // 语音
    QComboBox* voice_ = nullptr;
    QComboBox* lang_ = nullptr;
    QLineEdit* welcome_ = nullptr;
    QSlider* sensitivity_ = nullptr;
    QLabel* sensitivity_label_ = nullptr;
    QComboBox* barge_ = nullptr;
    QSpinBox* max_conc_ = nullptr;
    // 适配器
    QLineEdit* endpoint_ = nullptr;
    QLineEdit* agent_ = nullptr;
    QLineEdit* key_ = nullptr;
    QComboBox* sample_up_ = nullptr;
    QComboBox* sample_down_ = nullptr;
    QComboBox* frame_ = nullptr;
    bool loading_ = false;
    bool policy_ready_ = false;
    bool has_saved_key_ = false;
};

// ---------------- 设置 ----------------
class SettingsView : public QWidget {
public:
    SettingsView(AppController* ctrl, UiHost* host, QWidget* parent = nullptr);
    void refresh();

private:
    void build_audio_card(QWidget* parent, QGridLayout* grid, int col, int row);
    void build_recording_card(QWidget* parent, QGridLayout* grid, int col, int row);
    void build_notify_card(QWidget* parent, QGridLayout* grid, int col, int row);
    void build_general_card(QWidget* parent, QGridLayout* grid, int col, int row);
    void build_mail_card(QWidget* parent, QVBoxLayout* root);
    void build_tele_card(QWidget* parent, QVBoxLayout* root);
    void build_diag_card(QWidget* parent, QVBoxLayout* root);
    void build_upd_card(QWidget* parent, QVBoxLayout* root);
    void refresh_mail();
    void refresh_tele();
    void refresh_diag();
    void refresh_upd();
    void refresh_basics();
    void refresh_audio_devices();
    void on_audio_test_btn();
    void append_console_lines();
    void save_diag_modules();
    void export_diag_bundle();
    void save_setting(const std::string& key, const Json& value, const std::string& section);

    AppController* ctrl_;
    UiHost* host_;
    // 音频
    QComboBox* mic_ = nullptr;
    QComboBox* speaker_ = nullptr;
    QComboBox* ringtone_ = nullptr;
    QSlider* volume_ = nullptr;
    QLabel* volume_label_ = nullptr;
    Switch* aec_ = nullptr;
    Switch* ai_ns_ = nullptr;
    QPushButton* btn_audio_test_ = nullptr;
    QString audio_dev_sig_;
    bool audio_test_polling_ = false;
    // 录音
    Switch* rec_auto_ = nullptr;
    QComboBox* rec_format_ = nullptr;
    QLineEdit* rec_dir_ = nullptr;
    QComboBox* rec_retention_ = nullptr;
    Switch* rec_clean_ = nullptr;
    Switch* rec_mask_ = nullptr;
    // 通知
    Switch* notify_popup_ = nullptr;
    Switch* notify_transcript_ = nullptr;
    Switch* notify_missed_ = nullptr;
    // 常规
    Switch* gen_launch_ = nullptr;
    Switch* gen_tray_ = nullptr;
    QComboBox* gen_hotkey_ = nullptr;
    QComboBox* gen_lang_ = nullptr;
    QComboBox* gen_appearance_ = nullptr;
    // 邮件
    QLabel* mail_state_ = nullptr;
    Switch* mail_on_ = nullptr;
    QPushButton* btn_mail_test_ = nullptr;
    QLineEdit* mail_to_ = nullptr;
    QLineEdit* mail_from_ = nullptr;
    QLineEdit* mail_smtp_ = nullptr;
    QComboBox* mail_port_ = nullptr;
    QLineEdit* mail_pass_ = nullptr;
    QComboBox* mail_content_ = nullptr;
    QComboBox* mail_retry_ = nullptr;
    QLabel* mail_last_ = nullptr;
    QLabel* mail_today_ = nullptr;
    QLabel* mail_status_ = nullptr;
    QWidget* mail_form_ = nullptr;
    bool loading_mail_ = false;
    // 遥测
    QLabel* tele_state_ = nullptr;
    Switch* tele_on_ = nullptr;
    QPushButton* btn_tele_report_ = nullptr;
    QLineEdit* tele_url_ = nullptr;
    QLineEdit* tele_token_ = nullptr;
    QComboBox* tele_interval_ = nullptr;
    QComboBox* tele_report_interval_ = nullptr;
    QLineEdit* tele_node_ = nullptr;
    QLineEdit* tele_instance_ = nullptr;
    Switch* tele_report_version_ = nullptr;
    Switch* tele_remote_cfg_ = nullptr;
    Switch* tele_remote_upd_ = nullptr;
    Switch* tele_report_quality_ = nullptr;
    QLabel* tele_last_beat_ = nullptr;
    QLabel* tele_latency_ = nullptr;
    QLabel* tele_cfg_ver_ = nullptr;
    QLabel* tele_outbox_ = nullptr;
    QWidget* tele_form_ = nullptr;
    bool loading_tele_ = false;
    // 诊断
    QLabel* diag_state_ = nullptr;
    QPushButton* btn_diag_open_ = nullptr;
    QPushButton* btn_diag_export_ = nullptr;
    Switch* diag_sip_ = nullptr;
    Switch* diag_debug_ = nullptr;
    QWidget* diag_form_ = nullptr;
    QComboBox* diag_level_ = nullptr;
    QComboBox* diag_nic_ = nullptr;
    QComboBox* diag_size_ = nullptr;
    QLineEdit* diag_dir_ = nullptr;
    QComboBox* diag_keep_ = nullptr;
    QList<QPushButton*> diag_modules_;
    Switch* diag_redact_ = nullptr;
    Switch* diag_incident_ = nullptr;
    QLabel* diag_file_ = nullptr;
    QLabel* diag_pcap_ = nullptr;
    QLabel* diag_last_err_ = nullptr;
    QPushButton* diag_tab_debug_ = nullptr;
    QPushButton* diag_tab_sip_ = nullptr;
    QLabel* diag_log_meta_ = nullptr;
    QPlainTextEdit* diag_log_box_ = nullptr;
    QString diag_console_mode_ = "debug";
    size_t diag_console_lines_ = 0;
    bool diag_cleared_ = false;
    bool loading_diag_ = false;
    // 更新
    QLabel* upd_state_ = nullptr;
    QLabel* upd_current_ = nullptr;
    QPushButton* btn_check_update_ = nullptr;
    QLabel* upd_last_ = nullptr;
    Switch* upd_auto_ = nullptr;
    QComboBox* upd_freq_ = nullptr;
    QComboBox* upd_channel_ = nullptr;
    Switch* upd_auto_install_ = nullptr;
    QComboBox* upd_install_mode_ = nullptr;
    bool loading_upd_ = false;
};

}  // namespace calldesk::ui
