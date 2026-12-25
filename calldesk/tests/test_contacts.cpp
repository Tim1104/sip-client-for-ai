// SPDX-License-Identifier: GPL-3.0-or-later
// M5 测试：联系人仓库（CRUD/筛选/搜索/去重/AI 转人工开关与默认目标回退/候选人匹配/CSV 导入导出）
#include <memory>
#include <string>

#include "contacts/contact_repository.h"
#include "storage/database.h"
#include "storage/settings.h"

#include "test_harness.h"

using namespace calldesk;

namespace {

struct ContactFixture {
    Database db;
    SettingsStore settings{db};
    std::unique_ptr<ContactRepository> repo;

    ContactFixture() {
        db.open(":memory:");
        db.migrate();
        settings.load();
        repo = std::make_unique<ContactRepository>(db, &settings);
    }

    Contact add(const std::string& name, const std::string& number, const std::string& type,
                const std::string& ext = "", bool handover = false) {
        Contact c;
        c.name = name;
        c.number = number;
        c.type = type;
        c.ext = ext;
        c.ai_handover = handover;
        std::string err;
        CHECK(repo->save(c, &err));
        return c;
    }
};

}  // namespace

TEST(contact_crud_tabs_search_and_validation) {
    ContactFixture f;
    Contact chen = f.add("陈昱", "13800135621", "customer");
    Contact vip = f.add("吴思琪", "13900139000", "vip");
    vip.ai_whitelist = true;
    vip.company = "云栖科技";
    CHECK(f.repo->save(vip));
    Contact wang = f.add("王蕾", "8002", "colleague", "8002", true);
    CHECK(!chen.id.empty());
    CHECK(f.repo->get(chen.id, chen));
    CHECK_EQ(chen.type, std::string("customer"));

    // 分页/筛选
    ContactQuery q;
    CHECK_EQ(f.repo->count(q), 3);
    q.tab = "customer";
    CHECK_EQ(f.repo->count(q), 2);  // customer + vip
    q.tab = "vip";
    CHECK_EQ(f.repo->count(q), 1);
    q.tab = "colleague";
    CHECK_EQ(f.repo->count(q), 1);
    q.tab = "whitelist";
    CHECK_EQ(f.repo->count(q), 1);
    q = ContactQuery{};
    q.search = "云栖";
    CHECK_EQ(f.repo->count(q), 1);
    q.search = "8002";
    CHECK_EQ(f.repo->count(q), 1);
    q.search = "陈";
    const auto hits = f.repo->list(q);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    if (!hits.empty()) CHECK_EQ(hits[0].name, std::string("陈昱"));

    // 按号码查找（含格式化号码）
    Contact found;
    CHECK(f.repo->find_by_number("138 0013 5621", found));
    CHECK_EQ(found.id, chen.id);

    // 校验
    std::string err;
    Contact bad;
    bad.name = "";
    bad.number = "13800135621";
    CHECK(!f.repo->save(bad, &err));
    CHECK(!err.empty());
    Contact dup;
    dup.name = "重复";
    dup.number = "13800135621";
    err.clear();
    CHECK(!f.repo->save(dup, &err));
    CHECK_EQ(err, std::string("该号码已存在联系人"));
    Contact col;
    col.name = "无分机同事";
    col.type = "colleague";
    CHECK(!f.repo->save(col, &err));
    // 客户即使传 ai_handover 也会被忽略
    Contact cust;
    cust.name = "客户甲";
    cust.number = "13700137000";
    cust.ai_handover = true;
    CHECK(f.repo->save(cust, &err));
    Contact loaded;
    CHECK(f.repo->get(cust.id, loaded));
    CHECK(!loaded.ai_handover);

    // 更新保留 created_at
    const int64_t created = wang.created_at;
    wang.note = "已培训";
    wang.updated_at = 1700000000000LL;
    CHECK(f.repo->save(wang, &err));
    CHECK(f.repo->get(wang.id, loaded));
    CHECK_EQ(loaded.note, std::string("已培训"));
    CHECK_EQ(loaded.created_at, created);
    // 删除
    CHECK(f.repo->remove(cust.id, &err));
    CHECK(!f.repo->get(cust.id, loaded));
}

TEST(contact_ai_handover_toggle_and_targets) {
    ContactFixture f;
    const int64_t now = 1766628000000LL;
    Contact wang = f.add("王蕾", "8002", "colleague", "8002", false);
    Contact zhang = f.add("张弛", "8003", "colleague", "8003", false);
    // 队列 8005 始终第一
    auto targets = f.repo->handover_targets();
    CHECK_EQ(targets.size(), static_cast<size_t>(1));
    CHECK(targets[0].builtin_queue);
    CHECK_EQ(targets[0].ext, std::string("8005"));

    // 开启 → 候选按分机升序
    auto r = f.repo->set_ai_handover(wang.id, true, now);
    CHECK(r.ok);
    CHECK_EQ(r.toast, std::string("已开启 王蕾 的 AI 转人工"));
    r = f.repo->set_ai_handover(zhang.id, true, now);
    CHECK(r.ok);
    targets = f.repo->handover_targets();
    CHECK_EQ(targets.size(), static_cast<size_t>(3));
    CHECK_EQ(targets[0].ext, std::string("8005"));
    CHECK_EQ(targets[1].ext, std::string("8002"));
    CHECK_EQ(targets[2].ext, std::string("8003"));

    // 把默认转人工目标设为王蕾，再关闭 → 自动回退 8005 并提示
    CHECK(f.settings.set("ai.handover_target", Json(std::string("8002"))));
    r = f.repo->set_ai_handover(wang.id, false, now);
    CHECK(r.ok);
    CHECK(r.default_fell_back);
    CHECK_EQ(r.toast, std::string("已关闭 王蕾 的 AI 转人工，默认目标回退为 8005 · 客服二组"));
    CHECK_EQ(f.settings.get_string("ai.handover_target"), std::string("8005"));
    // 关闭非默认候选
    r = f.repo->set_ai_handover(zhang.id, false, now);
    CHECK(r.ok);
    CHECK(!r.default_fell_back);
    CHECK_EQ(r.toast, std::string("已关闭 张弛 的 AI 转人工"));
    CHECK_EQ(f.repo->handover_targets().size(), static_cast<size_t>(1));
    // 非同事不能开启
    Contact chen = f.add("陈昱", "13800135621", "customer");
    r = f.repo->set_ai_handover(chen.id, true, now);
    CHECK(!r.ok);
    CHECK(!r.error.empty());
}

TEST(contact_transfer_to_contact_resolution) {
    ContactFixture f;
    Contact wang = f.add("王蕾", "8002", "colleague", "8002", true);
    Contact zhang = f.add("张弛", "8003", "colleague", "8003", true);
    Contact wang2 = f.add("王小明", "8007", "colleague", "8007", true);
    f.add("陈昱", "13800135621", "customer");

    // 空 / 空白
    auto m = f.repo->resolve_ai_transfer_contact("   ");
    CHECK(m.kind == ContactMatch::Kind::Missing);
    CHECK_EQ(m.error, std::string("Missing required argument: contact"));
    // 分机精确
    m = f.repo->resolve_ai_transfer_contact("8002");
    CHECK(m.kind == ContactMatch::Kind::Ok);
    CHECK_EQ(m.ext, std::string("8002"));
    CHECK_EQ(m.name, std::string("王蕾"));
    // 内置队列
    m = f.repo->resolve_ai_transfer_contact("8005");
    CHECK(m.kind == ContactMatch::Kind::Ok);
    CHECK_EQ(m.name, std::string("客服二组"));
    m = f.repo->resolve_ai_transfer_contact("客服二组");
    CHECK(m.kind == ContactMatch::Kind::Ok);
    CHECK_EQ(m.ext, std::string("8005"));
    // 姓名精确
    m = f.repo->resolve_ai_transfer_contact("张弛");
    CHECK(m.kind == ContactMatch::Kind::Ok);
    CHECK_EQ(m.ext, std::string("8003"));
    // 唯一前缀/包含
    m = f.repo->resolve_ai_transfer_contact("张");
    CHECK(m.kind == ContactMatch::Kind::Ok);
    CHECK_EQ(m.ext, std::string("8003"));
    // 歧义
    m = f.repo->resolve_ai_transfer_contact("王");
    CHECK(m.kind == ContactMatch::Kind::Ambiguous);
    CHECK_EQ(m.error, std::string("Ambiguous contact: 王"));
    CHECK_EQ(m.candidates.size(), static_cast<size_t>(2));
    // 未开启/客户/不存在 → 统一 NotAvailable（不泄露存在性）
    f.repo->set_ai_handover(zhang.id, false, 0);
    m = f.repo->resolve_ai_transfer_contact("8003");
    CHECK(m.kind == ContactMatch::Kind::NotAvailable);
    CHECK_EQ(m.error, std::string("Contact not available for AI transfer: 8003"));
    m = f.repo->resolve_ai_transfer_contact("陈昱");
    CHECK(m.kind == ContactMatch::Kind::NotAvailable);
    m = f.repo->resolve_ai_transfer_contact("李四");
    CHECK(m.kind == ContactMatch::Kind::NotAvailable);
    (void)wang;
    (void)wang2;
}

TEST(contact_csv_import_export) {
    ContactFixture f;
    const std::string csv =
        "\xEF\xBB\xBF姓名,号码,类型,公司,分机,技能组,备注,标签\r\n"
        "陈昱,13800135621,个人客户,云栖科技,,,,\n"
        "王蕾,8002,同事,客服中心,8002,客服二组,骨干,投诉|英文\n"
        "吴思琪,13900139000,VIP,星辰集团,,,,\n"
        "\"=cmd|' /C calc'!A0\",13700137000,客户,,,,公式测试,\n"
        ",,,,,,,,\n";
    const int64_t now = 1766628000000LL;
    const ContactImportResult res = f.repo->import_csv(csv, now);
    CHECK_EQ(res.imported, 4);
    CHECK_EQ(res.failed, 1);  // 空姓名行
    CHECK_EQ(res.updated, 0);
    CHECK(!res.errors.empty());
    CHECK_EQ(f.repo->count(ContactQuery{}), 4);
    ContactQuery q;
    q.search = "王蕾";
    auto rows = f.repo->list(q);
    CHECK_EQ(rows.size(), static_cast<size_t>(1));
    if (!rows.empty()) {
        CHECK_EQ(rows[0].ext, std::string("8002"));
        CHECK_EQ(rows[0].group_name, std::string("客服二组"));
        CHECK_EQ(rows[0].tags.size(), static_cast<size_t>(2));
    }
    q.search = " cmd";  // 公式前缀被剥离
    CHECK_EQ(f.repo->count(q), 0);
    q.search = "cmd|";
    CHECK_EQ(f.repo->count(q), 1);
    q.search = "吴思琪";
    rows = f.repo->list(q);
    CHECK_EQ(rows.size(), static_cast<size_t>(1));
    if (!rows.empty()) CHECK_EQ(rows[0].type, std::string("vip"));

    // 重复导入同号码 → 更新而非新增
    const ContactImportResult again = f.repo->import_csv(csv, now + 1000);
    CHECK_EQ(again.imported, 0);
    CHECK_EQ(again.updated, 4);
    CHECK_EQ(f.repo->count(ContactQuery{}), 4);

    // 导出：BOM + 防公式注入
    const auto all = f.repo->list(ContactQuery{});
    const std::string out = ContactRepository::export_csv(all);
    CHECK(out.rfind("\xEF\xBB\xBF", 0) == 0);
    CHECK(out.find("姓名,号码,类型") != std::string::npos);
    CHECK(out.find("\n=cmd") == std::string::npos);  // 导入时已剥离公式前缀
    CHECK(out.find("cmd|") != std::string::npos);
    // 直接导出危险姓名 → 加单引号前缀
    Contact risky;
    risky.name = "=SUM(A1)";
    risky.number = "13600136000";
    const std::string risky_csv = ContactRepository::export_csv({risky});
    CHECK(risky_csv.find("'=SUM(A1)") != std::string::npos);

    // 表头缺姓名列
    const ContactImportResult bad = f.repo->import_csv("号码,类型\n138,客户\n", now);
    CHECK_EQ(bad.failed, 1);
    CHECK_EQ(bad.imported, 0);
}
