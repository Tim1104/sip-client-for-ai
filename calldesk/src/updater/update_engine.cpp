// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater/update_engine.h"

#include <filesystem>
#include <fstream>

#include "core/crypto.h"

namespace calldesk::updater {

UpdateEngine::UpdateEngine(UpdateConfig config, telemetry::IRelayHttp& http, IUpdateHost& host,
                           IUpdatePlatform& platform)
    : cfg_(std::move(config)), http_(http), host_(host), platform_(platform) {}

std::map<std::string, std::string> UpdateEngine::auth_headers(bool with_content_type) const {
    std::map<std::string, std::string> h;
    h["Accept"] = "application/json";
    if (with_content_type) h["Content-Type"] = "application/json";
    if (!cfg_.token.empty()) h["Authorization"] = "Bearer " + cfg_.token;
    return h;
}

std::string UpdateEngine::status_error(int status, const std::string& err) {
    if (status == 0) return err == "timeout" ? "timeout" : "network";
    if (status == 401 || status == 403) return "unauthorized";
    if (status == 429) return "rate-limited";
    if (status == 400 || status == 409 || status == 413 || status == 422) return "server-refused";
    if (status >= 500) return "http-5xx";
    return "network";
}

bool UpdateEngine::initialize(int64_t now_ms, std::string* error) {
    if (initialized_) return true;
    std::string jp = cfg_.journal_path;
    if (jp.empty()) {
        jp = (std::filesystem::path(cfg_.artifact_dir) / "updater-journal.sqlite").string();
    }
    std::error_code ec;
    const auto parent = std::filesystem::path(jp).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    if (!journal_.open(jp, error)) return false;
    // 首次运行记录当前稳定发布身份（基线）
    if (journal_.stable_release().empty()) {
        journal_.set_stable_if_absent(platform_.current_release());
    }
    initialized_ = true;
    recover(now_ms);
    return true;
}

void UpdateEngine::recover(int64_t now_ms) {
    JournalTask row;
    if (!journal_.active(&row)) return;
    const std::string& st = row.state;
    if (st == "claiming") {
        // 待发 accepted 报告由 flush_reports 重放（响应丢失/离线恢复）
        return;
    }
    if (st == "recovery_failed") {
        // 停止一切自动切换，等待人工修复
        last_reason_ = row.reason;
        return;
    }
    if (st == "prepared" || st == "downloading") {
        if (drain_paused_) {
            host_.resume_accepting();
            drain_paused_ = false;
        }
        journal_.transition(row.id, "failed", "updater_restarted", "failed", "updater_restarted",
                            now_ms);
        last_reason_ = "updater_restarted";
        return;
    }
    if (st == "draining") {
        // 未开始切换：恢复接听并结束任务
        const bool resumed = host_.resume_accepting();
        drain_paused_ = false;
        if (!resumed) {
            journal_.transition(row.id, "recovery_failed", "resume_failed", "recovery_failed",
                                "resume_failed", now_ms);
            last_reason_ = "resume_failed";
        } else {
            journal_.transition(row.id, "failed", "updater_restarted", "failed",
                                "updater_restarted", now_ms);
            last_reason_ = "updater_restarted";
        }
        return;
    }
    if (st == "installing" || st == "verifying" || st == "rolling_back") {
        // 切换可能已发生：恢复上一稳定版本
        rollback(row, "updater_restarted", now_ms);
        return;
    }
}

bool UpdateEngine::flush_reports(int64_t now_ms) {
    bool all_ok = true;
    for (const JournalTask& row : journal_.pending_reports()) {
        const std::string url =
            telemetry::join_relay_url(cfg_.base_url, "/updates/" + row.id + "/status");
        const Json body = build_status_body(row.report, row.report_reason);
        const telemetry::RelayHttpResponse resp =
            http_.post(url, body.dump(), auth_headers(true));
        if (resp.status == 200) {
            std::string err;
            if (!validate_status_response(resp.body, row.id, row.report, row.report_reason,
                                          &err)) {
                last_error_ = "bad-request";
                all_ok = false;
                break;
            }
            journal_.acknowledge(row.id, row.report, row.report_reason);
            if (row.report == kStateAccepted) journal_.mark_accepted(row.id, now_ms);
            last_error_.clear();
            continue;
        }
        if (row.report == kStateAccepted && (resp.status == 404 || resp.status == 409)) {
            // 未受理即被拒（任务过期/槽位被释放）：不执行、不产生终态上报
            journal_.transition(row.id, "failed", "acceptance_refused", "", "", now_ms);
            last_reason_ = "acceptance_refused";
            last_error_ = "server-refused";
            all_ok = false;
            break;
        }
        last_error_ = status_error(resp.status, resp.error);
        all_ok = false;
        break;
    }
    return all_ok;
}

void UpdateEngine::poll(int64_t now_ms) {
    last_poll_at_ms_ = now_ms;
    next_poll_at_ms_ =
        now_ms + static_cast<int64_t>(std::max(1, cfg_.poll_interval_sec)) * 1000;
    const telemetry::RelayHttpResponse resp =
        http_.get(telemetry::join_relay_url(cfg_.base_url, "/updates"), auth_headers(false));
    if (resp.status == 204) {
        last_check_no_task_ = true;
        last_error_.clear();
        return;
    }
    if (resp.status != 200) {
        last_check_no_task_ = false;
        last_error_ = status_error(resp.status, resp.error);
        return;
    }
    UpdateTask task;
    std::string err;
    if (!parse_update_task(resp.body, &task, &err)) {
        last_check_no_task_ = false;
        last_error_ = "bad-request";
        return;
    }
    last_check_no_task_ = false;
    last_error_.clear();
    // 已见过的任务（活动或终态）：终态再次投递不会重装
    JournalTask existing;
    if (journal_.get(task.task_id, &existing)) {
        last_error_ = "duplicate-task";
        return;
    }
    // 过期任务不受理、不执行（第一份上报必须 accepted 且必须在 expires_at 之前）
    if (now_ms >= task.expires_at_ms) {
        last_error_ = "task-expired";
        return;
    }
    // 先写受理意图（claiming）再上报 accepted；收到确认前不得执行
    journal_.claim(task.task_id, resp.body, now_ms);
    journal_.transition(task.task_id, "claiming", "", kStateAccepted, "", now_ms);
    if (!flush_reports(now_ms)) return;
    execute_prepared(now_ms);
}

void UpdateEngine::execute_prepared(int64_t now_ms) {
    JournalTask row;
    if (!journal_.active(&row) || row.state != "prepared") return;
    UpdateTask task;
    std::string err;
    if (!parse_update_task(row.task_json, &task, &err)) {
        fail_active(row, "task_invalid", now_ms);
        return;
    }
    if (!task_matches_local(task, cfg_.platform, cfg_.architecture)) {
        fail_active(row, "platform_mismatch", now_ms);
        return;
    }
    if (task.artifact.kind == "docker_image" || task.artifact.url.empty()) {
        fail_active(row, "unsupported_artifact", now_ms);
        return;
    }
    journal_.transition(row.id, kStateDownloading, "", kStateDownloading, "", now_ms);
    flush_reports(now_ms);

    std::string artifact_path;
    std::string fail;
    if (!download_artifact(task, &artifact_path, &fail)) {
        fail_active(row, fail.empty() ? "download_failed" : fail, now_ms);
        return;
    }
    std::string candidate;
    std::string previous = platform_.current_release();
    if (previous.empty()) previous = journal_.stable_release();
    if (!platform_.prepare(task, artifact_path, &candidate, &fail)) {
        fail_active(row, fail.empty() ? "prepare_failed" : fail, now_ms);
        return;
    }
    if (candidate.empty()) candidate = journal_.stable_release();
    // 记录排空意图与恢复所需身份（previous/candidate）
    journal_.transition(row.id, kStateDraining, "", kStateDraining, "", now_ms, previous,
                        candidate);
    drain_deadline_ms_ = now_ms + static_cast<int64_t>(std::max(0, cfg_.drain_timeout_sec)) * 1000;
    if (!host_.pause_accepting()) {
        fail_active(row, "drain_failed", now_ms);
        return;
    }
    drain_paused_ = true;
    flush_reports(now_ms);
    JournalTask updated;
    if (!journal_.get(row.id, &updated)) return;
    continue_draining(updated, now_ms);
}

void UpdateEngine::continue_draining(const JournalTask& row, int64_t now_ms) {
    if (row.state != kStateDraining) return;
    if (host_.active_calls() > 0) {
        if (now_ms >= drain_deadline_ms_) {
            fail_active(row, "drain_timeout", now_ms);
        }
        return;  // 等待在途通话结束
    }
    UpdateTask task;
    std::string err;
    if (!parse_update_task(row.task_json, &task, &err)) {
        fail_active(row, "task_invalid", now_ms);
        return;
    }
    journal_.transition(row.id, kStateInstalling, "", kStateInstalling, "", now_ms);
    flush_reports(now_ms);
    std::string fail;
    if (!platform_.install(task, row.candidate, &fail)) {
        rollback(row, fail.empty() ? "install_failed" : fail, now_ms);
        return;
    }
    journal_.transition(row.id, kStateVerifying, "", kStateVerifying, "", now_ms);
    flush_reports(now_ms);
    if (!platform_.verify(task, row.candidate, &fail)) {
        rollback(row, fail.empty() ? "verify_failed" : fail, now_ms);
        return;
    }
    if (drain_paused_) {
        host_.resume_accepting();
        drain_paused_ = false;
    }
    journal_.commit(row.id, row.candidate, now_ms);
    last_reason_.clear();
    flush_reports(now_ms);
}

void UpdateEngine::fail_active(const JournalTask& row, const std::string& reason,
                               int64_t now_ms) {
    const std::string safe = is_valid_reason_code(reason) ? reason : std::string("failed");
    if (drain_paused_) {
        host_.resume_accepting();
        drain_paused_ = false;
    }
    journal_.transition(row.id, kStateFailed, safe, kStateFailed, safe, now_ms);
    last_reason_ = safe;
    flush_reports(now_ms);
}

void UpdateEngine::rollback(const JournalTask& row, const std::string& reason, int64_t now_ms) {
    const std::string safe = is_valid_reason_code(reason) ? reason : std::string("failed");
    if (drain_paused_) {
        host_.resume_accepting();
        drain_paused_ = false;
    }
    journal_.transition(row.id, kStateRollingBack, safe, kStateRollingBack, safe, now_ms);
    flush_reports(now_ms);
    std::string fail;
    const bool ok = !row.previous.empty() && platform_.restore(row.previous, &fail);
    if (!ok) {
        journal_.transition(row.id, kStateRecoveryFailed, "restore_failed",
                            kStateRecoveryFailed, "restore_failed", now_ms);
        last_reason_ = "restore_failed";
    } else {
        journal_.transition(row.id, kStateRolledBack, safe, kStateRolledBack, safe, now_ms);
        last_reason_ = safe;
    }
    flush_reports(now_ms);
}

bool UpdateEngine::download_artifact(const UpdateTask& task, std::string* path,
                                     std::string* fail_reason) {
    const std::string url = resolve_artifact_url(cfg_.base_url, task);
    if (url.empty()) {
        if (fail_reason) *fail_reason = "download_failed";
        return false;
    }
    std::map<std::string, std::string> h;
    h["Accept"] = "application/octet-stream";
    if (artifact_uses_node_token(task) && !cfg_.token.empty()) {
        h["Authorization"] = "Bearer " + cfg_.token;
    }
    const telemetry::RelayHttpResponse resp = http_.get(url, h);
    if (resp.status != 200) {
        if (fail_reason) {
            *fail_reason = (resp.status == 0 && resp.error == "timeout") ? "download_timeout"
                                                                          : "download_failed";
        }
        return false;
    }
    if (static_cast<int64_t>(resp.body.size()) != task.artifact.size_bytes) {
        if (fail_reason) *fail_reason = "size_mismatch";
        return false;
    }
    if (sha256_hex(resp.body) != task.artifact.sha256) {
        if (fail_reason) *fail_reason = "checksum_mismatch";
        return false;
    }
    std::error_code ec;
    if (!cfg_.artifact_dir.empty()) {
        std::filesystem::create_directories(cfg_.artifact_dir, ec);
    }
    const std::string out_path =
        (std::filesystem::path(cfg_.artifact_dir) / (task.task_id + ".artifact")).string();
    std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (fail_reason) *fail_reason = "artifact_write_failed";
        return false;
    }
    ofs.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
    ofs.close();
    if (!ofs) {
        if (fail_reason) *fail_reason = "artifact_write_failed";
        return false;
    }
    if (path) *path = out_path;
    return true;
}

void UpdateEngine::tick(int64_t now_ms) {
    if (!initialized_) {
        if (!initialize(now_ms)) return;
    }
    const bool flushed = flush_reports(now_ms);
    JournalTask row;
    if (journal_.active(&row)) {
        if (row.state == "prepared" || row.state == "downloading") {
            execute_prepared(now_ms);
        } else if (row.state == "draining") {
            continue_draining(row, now_ms);
        }
        // claiming 等待 accepted 确认；recovery_failed 保持阻塞
        return;
    }
    if (!flushed) return;  // 待发终态报告未确认前不接收新任务
    if (now_ms >= next_poll_at_ms_) poll(now_ms);
}

bool UpdateEngine::check_now(int64_t now_ms) {
    if (!initialized_) {
        if (!initialize(now_ms)) return false;
    }
    const bool flushed = flush_reports(now_ms);
    JournalTask row;
    if (journal_.active(&row)) {
        if (row.state == "prepared" || row.state == "downloading") {
            execute_prepared(now_ms);
        } else if (row.state == "draining") {
            continue_draining(row, now_ms);
        }
        return true;
    }
    if (!flushed) return false;
    poll(now_ms);
    return last_check_no_task_ || last_error_.empty();
}

UpdateStats UpdateEngine::stats(int64_t now_ms) {
    (void)now_ms;
    UpdateStats s;
    s.initialized = initialized_;
    const auto pending = journal_.pending_reports();
    s.pending_reports = static_cast<int>(pending.size());
    s.has_pending_report = !pending.empty();
    JournalTask row;
    if (initialized_ && journal_.active(&row)) {
        s.state = row.state;
        s.active_task_id = row.id;
        UpdateTask task;
        std::string err;
        if (parse_update_task(row.task_json, &task, &err)) s.target_version = task.target_version;
    }
    s.last_reason = last_reason_;
    s.last_error = last_error_;
    s.next_poll_at_ms = next_poll_at_ms_;
    s.last_poll_at_ms = last_poll_at_ms_;
    s.last_check_no_task = last_check_no_task_;
    return s;
}

}  // namespace calldesk::updater
