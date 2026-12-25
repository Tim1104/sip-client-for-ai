// SPDX-License-Identifier: GPL-3.0-or-later
// 更新任务协议（PRD 7.6）：UpdateTaskResponse 严格解析、状态/原因码校验、状态上报体与响应校验。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/json.h"

namespace calldesk::updater {

// 进行态与终态（PRD 7.6.2）
inline constexpr const char* kStateAccepted = "accepted";
inline constexpr const char* kStateDownloading = "downloading";
inline constexpr const char* kStateDraining = "draining";
inline constexpr const char* kStateInstalling = "installing";
inline constexpr const char* kStateVerifying = "verifying";
inline constexpr const char* kStateRollingBack = "rolling_back";
inline constexpr const char* kStateSucceeded = "succeeded";
inline constexpr const char* kStateFailed = "failed";
inline constexpr const char* kStateRolledBack = "rolled_back";
inline constexpr const char* kStateRecoveryFailed = "recovery_failed";

bool is_update_state(const std::string& state);
bool is_terminal_state(const std::string& state);
// reason_code：^[a-z0-9_-]{1,64}$
bool is_valid_reason_code(const std::string& code);
bool parse_iso8601_utc(const std::string& s, int64_t* out_ms);

struct UpdateArtifact {
    std::string kind;
    std::string url;
    int64_t size_bytes = 0;
    std::string sha256;
    std::string image_id;  // docker_archive
    std::string image;     // docker_image（仅平台侧登记，节点不下载）
};

struct UpdateTask {
    std::string task_id;
    std::string target_version;
    std::string platform;      // windows / linux / macos（桌面扩展）
    std::string architecture;  // x64 / amd64 / arm64
    int64_t expires_at_ms = 0;
    std::string expires_at_raw;
    UpdateArtifact artifact;
};

// 严格解析任务 JSON：未知字段一律拒绝（额外字段禁止）。
bool parse_update_task(const Json& doc, UpdateTask* out, std::string* error);
bool parse_update_task(const std::string& body, UpdateTask* out, std::string* error);

// 任务平台/架构与本机是否匹配
bool task_matches_local(const UpdateTask& task, const std::string& platform,
                        const std::string& architecture);

// artifact 下载地址：相对路径拼 relay base；绝对 https 视为外部遗留地址（不带节点令牌）
std::string resolve_artifact_url(const std::string& base_url, const UpdateTask& task);
bool artifact_is_managed(const UpdateTask& task);
// 受管任务（相对路径 / 同源 https）才携带节点令牌
bool artifact_uses_node_token(const UpdateTask& task);

// 状态上报体：{state, reason_code?}（reason_code 仅对 failed/rolled_back/recovery_failed 等可选携带）
Json build_status_body(const std::string& state, const std::string& reason_code);

// 校验状态上报响应：task_id、state、reason_code 必须与请求一致；额外字段禁止
bool validate_status_response(const std::string& body, const std::string& task_id,
                              const std::string& state, const std::string& reason_code,
                              std::string* error);

}  // namespace calldesk::updater
