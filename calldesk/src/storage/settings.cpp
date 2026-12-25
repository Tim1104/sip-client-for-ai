// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage/settings.h"

#include <vector>

namespace calldesk {

SettingsStore::SettingsStore(Database& db) : db_(db) { root_ = defaults(); }

Json SettingsStore::defaults() {
    Json root = Json::object();
    Json audio = Json::object();
    audio["input"] = "default";
    audio["output"] = "default";
    audio["ringtone"] = "classic";
    audio["volume"] = 72;
    audio["aec"] = true;
    audio["ai_ns"] = true;
    root["audio"] = audio;

    Json rec = Json::object();
    rec["auto"] = true;
    rec["format"] = "wav16";
    rec["dir"] = "~/CallDesk/recordings";
    rec["retention_days"] = 180;
    rec["auto_clean"] = true;
    rec["mask_sensitive"] = true;
    root["recording"] = rec;

    Json notify = Json::object();
    notify["incoming_popup"] = true;
    notify["transcript_done"] = true;
    notify["missed_reminder"] = true;
    root["notify"] = notify;

    Json general = Json::object();
    general["launch_at_login"] = true;
    general["minimize_to_tray"] = true;
    general["answer_hotkey"] = "F8";
    general["language"] = "zh-CN";
    general["appearance"] = "system";
    root["general"] = general;

    Json mail = Json::object();
    mail["enabled"] = false;
    mail["to"] = "call-records@yunqi.example.com";
    mail["from"] = "calldesk@yunqi.example.com";
    mail["smtp_host"] = "smtp.yunqi.example.com";
    mail["smtp_port"] = 465;
    mail["smtp_tls"] = "ssl";
    mail["pass_ref"] = kMailPassRef;
    mail["content"] = "summary";
    mail["retry"] = "2x1m";
    root["mail"] = mail;

    Json telemetry = Json::object();
    telemetry["enabled"] = false;
    telemetry["relay_base_url"] = "https://platform.example.com/api/v1/sip-relay";
    telemetry["node_token_ref"] = kTeleTokenRef;
    telemetry["instance_id"] = "";
    telemetry["heartbeat_interval_sec"] = 30;
    telemetry["report_interval_sec"] = 60;
    telemetry["node_label"] = "上海客服中心 · 坐席 8001";
    telemetry["report_version"] = true;
    telemetry["accept_remote_config"] = true;
    telemetry["allow_remote_update"] = true;
    telemetry["report_quality"] = true;
    root["telemetry"] = telemetry;

    Json ai = Json::object();
    ai["endpoint"] = "wss://platform.yunqi.example.com/api/v1/pipecat/realtime";
    ai["agent_id"] = "4dd560c2-dacb-4f62-9009-545ea2e63984";
    ai["api_key_ref"] = kAiKeyRef;
    ai["sample_rate_up"] = 16000;
    ai["sample_rate_down"] = 8000;
    ai["frame_ms"] = 20;
    ai["voice"] = "xiaoqing";
    ai["lang"] = "zh-CN";
    ai["welcome"] = "您好，这里是云栖客服中心，请问有什么可以帮您？";
    ai["barge_sensitivity"] = 55;
    ai["barge_action"] = "listen";
    ai["max_concurrency"] = 20;
    ai["auto_answer_incoming"] = true;
    ai["allow_human_takeover"] = true;
    ai["timeout_to_human"] = true;
    ai["timeout_sec"] = 6;
    ai["pause_tts_on_hold"] = true;
    ai["handover_target"] = "8005";
    ai["handover_fallback"] = "13800176600";
    Json triggers = Json::array();
    triggers.push_back("ask");
    triggers.push_back("low");
    triggers.push_back("timeout");
    triggers.push_back("barge");
    ai["handover_triggers"] = triggers;
    ai["handover_prompt"] = true;
    ai["ws_reconnect_max"] = 3;
    ai["lifecycle"] = "on-demand";
    root["ai"] = ai;

    Json diag = Json::object();
    diag["sip_capture"] = false;
    diag["debug_log"] = false;
    diag["level"] = "debug";
    diag["nic"] = "auto";
    diag["max_file_mb"] = 50;
    diag["dir"] = "";
    diag["keep_days"] = 7;
    Json modules = Json::array();
    modules.push_back("sip");
    modules.push_back("udp");
    modules.push_back("rtp");
    modules.push_back("ai");
    modules.push_back("asr");
    diag["modules"] = modules;
    diag["redact"] = true;
    diag["auto_keep_incident"] = true;
    root["diag"] = diag;

    Json updater = Json::object();
    updater["auto_check"] = true;
    updater["frequency"] = "daily";
    updater["channel"] = "stable";
    updater["auto_install"] = true;
    updater["install_mode"] = "silent_next_launch";
    root["updater"] = updater;
    return root;
}

void SettingsStore::merge_into(Json& base, const Json& overlay) {
    if (!base.is_object() || !overlay.is_object()) {
        base = overlay;
        return;
    }
    for (const auto& kv : overlay.members()) {
        if (base.contains(kv.first) && base[kv.first].is_object() && kv.second.is_object()) {
            merge_into(base[kv.first], kv.second);
        } else {
            base[kv.first] = kv.second;
        }
    }
}

bool SettingsStore::load(std::string* error) {
    root_ = defaults();
    std::vector<SqlRow> rows =
        db_.query_rows("SELECT key, value FROM settings ORDER BY key;", {}, error);
    for (const auto& row : rows) {
        if (row.size() < 2) continue;
        const std::string key = row[0].as_text();
        Json parsed;
        if (!Json::parse(row[1].as_text(), parsed) || !parsed.is_object()) continue;
        if (root_.contains(key) && root_[key].is_object()) {
            merge_into(root_[key], parsed);
        } else {
            root_[key] = parsed;
        }
    }
    return true;
}

std::string SettingsStore::top_section(const std::string& dotted) {
    const auto pos = dotted.find('.');
    return pos == std::string::npos ? dotted : dotted.substr(0, pos);
}

Json SettingsStore::get(const std::string& dotted_path) const {
    const Json* cur = &root_;
    size_t start = 0;
    while (start <= dotted_path.size()) {
        const auto pos = dotted_path.find('.', start);
        const std::string key =
            pos == std::string::npos ? dotted_path.substr(start)
                                     : dotted_path.substr(start, pos - start);
        const Json* next = cur->find(key);
        if (!next) return Json();
        cur = next;
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return *cur;
}

std::string SettingsStore::get_string(const std::string& dotted_path, const std::string& def) const {
    Json v = get(dotted_path);
    return v.is_string() ? v.as_string() : def;
}

int SettingsStore::get_int(const std::string& dotted_path, int def) const {
    Json v = get(dotted_path);
    return v.is_number() ? static_cast<int>(v.as_int(def)) : def;
}

bool SettingsStore::get_bool(const std::string& dotted_path, bool def) const {
    Json v = get(dotted_path);
    return v.is_bool() ? v.as_bool(def) : def;
}

bool SettingsStore::save_section(const std::string& section, std::string* error) {
    if (!root_.contains(section)) return true;
    return db_.exec(
        "INSERT INTO settings(key, value) VALUES(?, ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value;",
        {SqlValue::text(section), SqlValue::text(root_[section].canonical())}, error);
}

bool SettingsStore::set(const std::string& dotted_path, const Json& value, std::string* error) {
    const std::string section = top_section(dotted_path);
    if (dotted_path.find('.') == std::string::npos) {
        root_[section] = value;
        return save_section(section, error);
    }
    Json* cur = &root_[section];
    if (!cur->is_object()) *cur = Json::object();
    size_t start = section.size() + 1;
    while (start <= dotted_path.size()) {
        const auto pos = dotted_path.find('.', start);
        const std::string key =
            pos == std::string::npos ? dotted_path.substr(start)
                                     : dotted_path.substr(start, pos - start);
        if (pos == std::string::npos) {
            (*cur)[key] = value;
            break;
        }
        if (!cur->contains(key) || !(*cur)[key].is_object()) (*cur)[key] = Json::object();
        cur = &(*cur)[key];
        start = pos + 1;
    }
    return save_section(section, error);
}

}  // namespace calldesk
