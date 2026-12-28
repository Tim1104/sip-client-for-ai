// SPDX-License-Identifier: GPL-3.0-or-later
// 最小断言框架 + 规则模块单测（不依赖 Qt / 网络 / 外部框架）
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "core/rules/config_rules.h"
#include "core/rules/transfer_rules.h"

using namespace calldesk::rules;

namespace {

int g_failed = 0;
int g_passed = 0;

void check(bool cond, const std::string& what) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cout << "  FAIL: " << what << "\n";
    }
}

#define EXPECT_OK(expr, label) check((expr).ok, (label))
#define EXPECT_ERR(expr, msg, label)                                   \
    do {                                                               \
        const auto _r = (expr);                                        \
        check(!_r.ok && _r.message == (msg), (label));                 \
    } while (0)

void test_ai_connection() {
    std::cout << "[ai connection]\n";
    EXPECT_OK(validate_ai_connection(
                  "wss://platform.yunqi.example.com/api/v1/pipecat/realtime",
                  "4dd560c2-dacb-4f62-9009-545ea2e63984", "sk-live-x"),
              "valid wss + uuid + key");
    EXPECT_ERR(validate_ai_connection("", "4dd560c2-dacb-4f62-9009-545ea2e63984", "sk"),
               "请填写 AI 接入地址", "empty endpoint");
    EXPECT_ERR(validate_ai_connection("http://x", "4dd560c2-dacb-4f62-9009-545ea2e63984", "sk"),
               "AI 接入地址需以 wss:// 开头（本机调试可用 ws://127.0.0.1）", "non wss");
    EXPECT_OK(validate_ai_endpoint("ws://127.0.0.1:8080/ws"), "local ws allowed");
    EXPECT_OK(validate_ai_endpoint("ws://localhost"), "localhost ws allowed");
    EXPECT_OK(validate_ai_endpoint("ws://[::1]:9000/x"), "ipv6 local ws allowed");
    EXPECT_ERR(validate_ai_endpoint("ws://example.com/ws"),
               "AI 接入地址需以 wss:// 开头（本机调试可用 ws://127.0.0.1）", "remote ws rejected");
    EXPECT_ERR(validate_ai_endpoint("wss://"), "AI 接入地址需以 wss:// 开头（本机调试可用 ws://127.0.0.1）",
               "wss without host");
    // 顺序：地址 → Agent → Key
    EXPECT_ERR(validate_ai_connection("wss://h/x", "", ""), "请填写 Agent ID", "missing agent before key");
    EXPECT_ERR(validate_ai_connection("wss://h/x", "abc", "sk"),
               "Agent ID 需为标准 UUID，例如 4dd560c2-dacb-4f62-9009-545ea2e63984",
               "bad agent");
    EXPECT_ERR(validate_ai_connection("wss://h/x", "4dd560c2-dacb-4f62-9009-545ea2e63984", " "),
               "请填写 API Key", "empty key");
    check(normalize_uuid(" 4DD560C2-DACB-4F62-9009-545EA2E63984 ") ==
              "4dd560c2-dacb-4f62-9009-545ea2e63984",
          "normalize uuid lowercases and trims");
    check(is_local_ws_endpoint("ws://localhost:8080/a") && !is_local_ws_endpoint("ws://10.0.0.1"),
          "is_local_ws_endpoint");
}

void test_telemetry_url() {
    std::cout << "[telemetry url]\n";
    EXPECT_OK(validate_telemetry_url("https://platform.yunqi.example.com/api/v1/sip-relay"), "https base");
    EXPECT_OK(validate_telemetry_url("https://platform.example.com"), "https root");
    EXPECT_OK(validate_telemetry_url("http://127.0.0.1:8000/api/v1/sip-relay"), "local http");
    EXPECT_OK(validate_telemetry_url("http://localhost:8000/x"), "localhost http");
    EXPECT_OK(validate_telemetry_url("http://[::1]:8000"), "ipv6 loopback http");
    const std::string err =
        "遥测网关地址需为 https:// 开头（本机调试可用 http://127.0.0.1），且不能带 query 或 fragment";
    EXPECT_ERR(validate_telemetry_url(""), err, "empty");
    EXPECT_ERR(validate_telemetry_url("http://foo.example.com/x"), err, "remote http");
    EXPECT_ERR(validate_telemetry_url("https://h/api/v1/sip-relay?x=1"), err, "query rejected");
    EXPECT_ERR(validate_telemetry_url("https://h/api#frag"), err, "fragment rejected");
    EXPECT_ERR(validate_telemetry_url("https://user:pw@h/x"), err, "userinfo rejected");
    EXPECT_ERR(validate_telemetry_url("ftp://h/x"), err, "bad scheme");
    EXPECT_ERR(validate_telemetry_url("ws://127.0.0.1:8000/"), err, "ws rejected");
}

void test_handover_fields() {
    std::cout << "[handover fields]\n";
    EXPECT_OK(validate_fallback_phone("138 0017 6600"), "spaces allowed");
    EXPECT_OK(validate_fallback_phone("+86 13800176600"), "plus allowed");
    EXPECT_OK(validate_fallback_phone("12345"), "5 digits");
    EXPECT_OK(validate_fallback_phone("1234"), "4-digit extension allowed");
    EXPECT_OK(validate_fallback_phone("852 1234 5678"), "Hong Kong number allowed");
    EXPECT_OK(validate_fallback_phone("sip:8005@192.168.1.117"), "internal SIP URI allowed");
    EXPECT_OK(validate_fallback_phone("8005@example.com"), "SIP user@domain allowed");
    EXPECT_OK(validate_fallback_phone("1006*8005"), "extension with star allowed");
    EXPECT_ERR(validate_fallback_phone("138&abcd&0000"), "兜底号码不能为空，且只能包含数字、字母及 + * # . - ( ) @ : 等字符",
               "ampersand rejected");
    EXPECT_ERR(validate_fallback_phone(""), "兜底号码不能为空，且只能包含数字、字母及 + * # . - ( ) @ : 等字符", "empty phone");

    EXPECT_OK(validate_handover_triggers({"ask"}), "one trigger");
    EXPECT_OK(validate_handover_triggers({"ask", "low", "timeout", "barge"}), "four triggers");
    EXPECT_ERR(validate_handover_triggers({}), "至少保留一个触发转人工的条件", "no trigger");
    EXPECT_ERR(validate_handover_triggers({"unknown"}), "至少保留一个触发转人工的条件",
               "unknown trigger ignored");

    check(clamp_max_concurrency(0) == 1 && clamp_max_concurrency(51) == 50 &&
              clamp_max_concurrency(20) == 20,
          "clamp max concurrency 1..50");
}

void test_handover_candidates() {
    std::cout << "[handover candidates]\n";
    const std::vector<ContactTarget> agents = {
        {"8003", "张弛", true}, {"8002", "王蕾", true}, {"8004", "李强", false}};
    const auto cands = build_handover_candidates(agents);
    check(cands.size() == 3, "queue + 2 enabled agents");
    check(cands[0].ext == "8005" && cands[0].name == "客服二组", "queue first");
    check(cands[1].ext == "8002" && cands[2].ext == "8003", "agents sorted ascending by ext");
}

void test_resolve_contact() {
    std::cout << "[transfer_to_contact]\n";
    const std::vector<ContactTarget> cands = build_handover_candidates(
        {{"8003", "张弛", true}, {"8002", "王蕾", true}, {"8004", "李强", false}});

    auto r = resolve_contact("王蕾", cands);
    check(r.ok() && r.ext == "8002", "exact name");
    r = resolve_contact("8003", cands);
    check(r.ok() && r.ext == "8003", "exact extension");
    r = resolve_contact(" 8005 ", cands);
    check(r.ok() && r.ext == "8005", "queue by ext");
    r = resolve_contact("客服二组", cands);
    check(r.ok() && r.ext == "8005", "queue by name");
    r = resolve_contact("王", cands);
    check(r.ok() && r.ext == "8002", "unique prefix");
    r = resolve_contact("蕾", cands);
    check(r.ok() && r.ext == "8002", "unique contains");

    r = resolve_contact("", cands);
    check(!r.ok() && r.error == "Missing required argument: contact", "empty contact");
    r = resolve_contact("   ", cands);
    check(!r.ok() && r.error == "Missing required argument: contact", "blank contact");
    r = resolve_contact("李强", cands);
    check(!r.ok() && r.error == "Contact not available for AI transfer: 李强", "disabled contact hidden");
    r = resolve_contact("9999", cands);
    check(!r.ok() && r.error == "Contact not available for AI transfer: 9999", "unknown ext");
    r = resolve_contact("不存在", cands);
    check(!r.ok() && r.error == "Contact not available for AI transfer: 不存在", "unknown name");

    // 重名/前缀歧义
    const std::vector<ContactTarget> dup = build_handover_candidates(
        {{"8002", "王蕾", true}, {"8006", "王蕾", true}, {"8007", "王强", true}});
    r = resolve_contact("王蕾", dup);
    check(!r.ok() && r.error == "Ambiguous contact: 王蕾" && r.candidates.size() == 2 &&
              r.candidates[0] == "8002 王蕾" && r.candidates[1] == "8006 王蕾",
          "duplicate exact name is ambiguous");
    r = resolve_contact("王", dup);
    check(!r.ok() && r.error == "Ambiguous contact: 王" && r.candidates.size() == 3,
          "prefix ambiguous across 3");
}

void test_validate_extension() {
    std::cout << "[transfer_to_extension]\n";
    auto r = validate_extension("8002");
    check(r.ok() && r.ext == "8002", "plain ext ok");
    r = validate_extension("");
    check(!r.ok() && r.error == "Missing required argument: extension", "missing ext");
    r = validate_extension("80a2");
    check(!r.ok() && r.error == "Extension must contain digits only", "non digit ext");
    r = validate_extension("80");
    check(!r.ok() && r.error == "Extension length must be between 3 and 6", "too short");
    r = validate_extension("1234567");
    check(!r.ok() && r.error == "Extension length must be between 3 and 6", "too long");

    ExtPolicy p;
    p.allowed = {"1000-2999", "8005"};
    p.blocked = {"1500", "1600-1699"};
    r = validate_extension("1500", p);
    check(!r.ok() && r.error == "Extension 1500 is blocked by policy", "blocked entry");
    r = validate_extension("1650", p);
    check(!r.ok() && r.error == "Extension 1650 is blocked by policy", "blocked range");
    r = validate_extension("3000", p);
    check(!r.ok() && r.error == "Extension 3000 is not allowed by policy", "not in allow list");
    r = validate_extension("8005", p);
    check(r.ok(), "allowed explicit");
    r = validate_extension("1200", p);
    check(r.ok(), "allowed inside range");

    ExtPolicy p2;
    p2.min_len = 4;
    p2.max_len = 4;
    r = validate_extension("800", p2);
    check(!r.ok() && r.error == "Extension length must be between 4 and 4", "custom length policy");
}

}  // namespace

int main() {
    test_ai_connection();
    test_telemetry_url();
    test_handover_fields();
    test_handover_candidates();
    test_resolve_contact();
    test_validate_extension();
    std::cout << "\n"
              << (g_failed == 0 ? "ALL PASS" : "FAILED") << ": " << g_passed << " passed, "
              << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
