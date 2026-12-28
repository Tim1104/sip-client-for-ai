// SPDX-License-Identifier: GPL-3.0-or-later
// 存储层测试：SQLite 迁移、参数化查询、设置持久化、钥匙串（内存 + 文件加密回退）
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "core/crypto.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"

#include "test_harness.h"
#include "app/theme.h"
#include "app/i18n.h"
#include "app/about_info.h"

using namespace calldesk;

TEST(database_open_migrate_and_persist) {
    const std::string path = "/tmp/calldesk_test_storage_" + uuid_v4() + ".db";
    {
        Database db;
        std::string err;
        CHECK(db.open(path, &err));
        CHECK(db.migrate(&err));
        CHECK_EQ(db.schema_version(), 1);
        SettingsStore s(db);
        CHECK(s.load());
        CHECK_EQ(s.get_int("ai.max_concurrency"), 20);
        CHECK(s.get_bool("recording.auto"));
        CHECK(s.set("ai.agent_id", Json("11111111-2222-4333-8444-555555555555"), &err));
        CHECK(s.set("telephony_missing.path", Json("x"), &err));
    }
    {
        Database db;
        std::string err;
        CHECK(db.open(path, &err));
        CHECK(db.migrate(&err));
        SettingsStore s(db);
        CHECK(s.load());
        CHECK_EQ(s.get_string("ai.agent_id"),
                 std::string("11111111-2222-4333-8444-555555555555"));
        // 默认值仍在（深合并）
        CHECK_EQ(s.get_string("ai.welcome"), std::string("您好，这里是云栖客服中心，请问有什么可以帮您？"));
        CHECK_EQ(s.get_string("ai.handover_target"), std::string("8005"));
    }
    std::remove(path.c_str());
}

TEST(database_parameterized_and_transaction) {
    Database db;
    std::string err;
    CHECK(db.open(":memory:", &err));
    CHECK(db.migrate(&err));
    CHECK(db.begin(&err));
    CHECK(db.exec("INSERT INTO contacts(id, name, number) VALUES(?,?,?)",
                  {SqlValue::text("ct_1"), SqlValue::text("陈昱"), SqlValue::text("13800135621")},
                  &err));
    CHECK(db.rollback());
    CHECK_EQ(db.query_int("SELECT COUNT(*) FROM contacts"), 0);
    // 注入尝试：值作为参数绑定，不会改变 SQL 语义
    CHECK(db.exec("DELETE FROM contacts WHERE name = ?", {SqlValue::text("' OR '1'='1")}, &err));
    CHECK(db.exec("INSERT INTO contacts(id, name, number) VALUES(?,?,?)",
                  {SqlValue::text("ct_2"), SqlValue::text("王蕾"), SqlValue::text("8002")}, &err));
    auto rows = db.query_rows("SELECT name FROM contacts WHERE number = ?", {SqlValue::text("8002")});
    CHECK_EQ(rows.size(), 1u);
    if (!rows.empty()) CHECK_EQ(rows[0][0].as_text(), std::string("王蕾"));
}

TEST(settings_defaults_match_prd) {
    Json d = SettingsStore::defaults();
    CHECK_EQ(d.at("recording").at("retention_days").as_int(), 180);
    CHECK_EQ(d.at("audio").at("volume").as_int(), 72);
    CHECK_EQ(d.at("telemetry").at("heartbeat_interval_sec").as_int(), 30);
    CHECK_EQ(d.at("telemetry").at("report_interval_sec").as_int(), 60);
    CHECK_EQ(d.at("diag").at("keep_days").as_int(), 7);
    CHECK_EQ(d.at("diag").at("modules").size(), 5u);
    CHECK_EQ(d.at("ai").at("handover_fallback").as_string(), std::string("13800176600"));
    CHECK_EQ(d.at("ai").at("timeout_sec").as_int(), 6);
    CHECK(d.at("general").at("minimize_to_tray").as_bool());
    // 不预留企业/租户字段（Q37）
    CHECK(!d.at("telemetry").contains("org"));
    CHECK(!d.at("telemetry").contains("tenant"));
}

TEST(keychain_memory_and_file_fallback) {
    MemoryKeychain mem;
    std::string out;
    CHECK(!mem.get("ai.api_key", out));
    CHECK(mem.set("ai.api_key", "sk-test-123"));
    CHECK(mem.get("ai.api_key", out));
    CHECK_EQ(out, std::string("sk-test-123"));
    CHECK(mem.remove("ai.api_key"));
    CHECK(!mem.has("ai.api_key"));

    const std::string path = "/tmp/calldesk_test_secrets_" + uuid_v4() + ".json";
    {
        FileKeychain kc(path);
        CHECK(kc.set("relay.node_token", "sipn_abc"));
        CHECK(kc.set("mail.smtp.pass", "auth-code"));
    }
    {
        FileKeychain kc(path);
        std::string token;
        CHECK(kc.get("relay.node_token", token));
        CHECK_EQ(token, std::string("sipn_abc"));
        // 文件内容不含明文凭证
        FILE* f = std::fopen(path.c_str(), "rb");
        CHECK(f != nullptr);
        if (f) {
            std::string content;
            char buf[512];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) content.append(buf, n);
            std::fclose(f);
            CHECK(content.find("sipn_abc") == std::string::npos);
            CHECK(content.find("auth-code") == std::string::npos);
        }
        CHECK(kc.remove("mail.smtp.pass"));
        CHECK(!kc.has("mail.smtp.pass"));
    }
    std::remove(path.c_str());
    CHECK_EQ(keychain_key_from_ref("keychain://ai.api_key"), std::string("ai.api_key"));
}

TEST(theme_i18n_about) {
    CHECK_EQ(theme::color("--primary"), std::string("#2563EB"));
    CHECK_EQ(theme::color("--ai"), std::string("#6D4AFF"));
    CHECK_EQ(theme::kSidebarWidth, 216);
    CHECK_EQ(theme::kTopbarHeight, 62);
    CHECK_EQ(theme::kRadiusCard, 14);
    CHECK_EQ(std::string(i18n::view_meta("settings").title), std::string("设置"));
    i18n::set_language("en");
    CHECK_EQ(i18n::tr("nav.dialer"), std::string("Dialer"));
    i18n::set_language("zh-CN");
    CHECK_EQ(i18n::tr("toast.muted"), std::string("麦克风已静音"));
    const std::string about = about_notice_text();
    CHECK(about.find("GPL") != std::string::npos);
    CHECK(about.find("PJSIP") != std::string::npos);
    CHECK(about.find("COPYING.PJSIP") != std::string::npos);
    CHECK(about.find("THIRD-PARTY-NOTICES") != std::string::npos);
    CHECK(about.find("https://") != std::string::npos);
}
