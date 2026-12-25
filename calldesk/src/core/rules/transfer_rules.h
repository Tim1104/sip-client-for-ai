// SPDX-License-Identifier: GPL-3.0-or-later
// PRD 7.3.8：transfer_to_contact 解析规则、transfer_to_extension 校验、默认转人工目标候选
#pragma once

#include <string>
#include <vector>

namespace calldesk::rules {

// 联系人 / 队列候选项（对应「联系人 → 同事」与内置队列 8005）
struct ContactTarget {
    std::string ext;          // 分机 / 队列号
    std::string name;         // 姓名 / 队列名
    bool ai_handover = false; // 「可接 AI 转人工」
};

// 分机白/黑名单策略（可来自 manifest：transfer_allowed/blocked_extensions 等）
struct ExtPolicy {
    int min_len = 3;
    int max_len = 6;
    std::vector<std::string> allowed;  // 空 = 不限制；条目支持 "1000" 或 "1000-2999"，可用逗号分隔
    std::vector<std::string> blocked;
};

struct Resolution {
    enum class Status { Ok, Error };
    Status status = Status::Error;
    std::string ext;                      // Ok 时的目标分机
    std::string error;                    // Error 时回传给 AI 的 error 文本
    std::vector<std::string> candidates;  // 仅歧义时给出，如 "8002 王蕾"
    bool ok() const { return status == Status::Ok; }
};

// 候选集：内置队列排第一，其余为开启「可接 AI 转人工」的同事，按分机号升序
std::vector<ContactTarget> build_handover_candidates(
    const std::vector<ContactTarget>& agents,
    const std::string& queue_ext = "8005",
    const std::string& queue_name = "客服二组");

// transfer_to_contact：contact 为姓名或分机号（7.3.8）
//   1) 空 → Missing required argument: contact
//   2) 纯数字且 3–6 位 → 候选分机精确匹配
//   3) 否则姓名：精确 → 唯一前缀/包含；多个 → Ambiguous contact（附 candidates）
//   4) 未命中（不存在 / 非同事 / 未开启「可接 AI 转人工」）→ Contact not available for AI transfer
Resolution resolve_contact(const std::string& contact,
                          const std::vector<ContactTarget>& candidates);

// transfer_to_extension：分机号校验（7.3.8，顺序固定）
Resolution validate_extension(const std::string& extension, const ExtPolicy& policy = {});

}  // namespace calldesk::rules
