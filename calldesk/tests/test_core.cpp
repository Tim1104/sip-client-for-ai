// SPDX-License-Identifier: GPL-3.0-or-later
// 基础库测试：JSON / SHA-256 / 时间 / 号码格式化与脱敏 / 主叫分类
#include "core/crypto.h"
#include "core/format.h"
#include "core/json.h"
#include "core/time_util.h"

#include "test_harness.h"

using namespace calldesk;

TEST(json_parse_and_dump) {
    Json j;
    std::string err;
    CHECK(Json::parse(R"({"b":1,"a":[true,null,"x\n",2.5],"c":{"k":"v"}})", j, &err));
    CHECK(j.is_object());
    CHECK_EQ(j.at("a").size(), 4u);
    CHECK_EQ(j.at("a").items()[2].as_string(), std::string("x\n"));
    CHECK_EQ(j.at("b").as_int(), 1);
    // 对象键按字典序 → canonical 稳定
    CHECK_EQ(j.dump(), std::string(R"({"a":[true,null,"x\n",2.5],"b":1,"c":{"k":"v"}})"));
    CHECK_EQ(j.canonical(), j.dump());
    CHECK(!Json::parse("{bad", j, &err));
    CHECK(!err.empty());
}

TEST(json_unicode_escape) {
    Json j;
    CHECK(Json::parse(R"({"s":"\u4e2d\u6587"})", j));
    CHECK_EQ(j.at("s").as_string(), std::string("中文"));
}

TEST(json_number_forms) {
    Json j;
    CHECK(Json::parse("-12 0 3.5 1e3", j) == false);  // 多个顶层值非法
    CHECK(Json::parse("-12", j));
    CHECK(j.is_int());
    CHECK_EQ(j.as_int(), -12);
    Json d;
    CHECK(Json::parse("3.5e2", d));
    CHECK_EQ(static_cast<int>(d.as_number()), 350);
}

TEST(sha256_known_vectors) {
    CHECK_EQ(sha256_hex(""),
             std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK_EQ(sha256_hex("abc"),
             std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

TEST(base64_roundtrip) {
    CHECK_EQ(base64_encode("hello"), std::string("aGVsbG8="));
    CHECK_EQ(base64_decode("aGVsbG8="), std::string("hello"));
    CHECK_EQ(base64_decode(base64_encode("CallDesk 中文")), std::string("CallDesk 中文"));
    CHECK_EQ(uuid_v4().size(), 36u);
}

TEST(time_formatting) {
    // 2026-12-25T01:57:20.000Z
    CivilTime t;
    t.year = 2026; t.month = 12; t.day = 25; t.hour = 1; t.minute = 57; t.second = 20;
    Millis ms = ms_from_civil_utc(t);
    CHECK_EQ(iso8601_utc(ms), std::string("2026-12-25T01:57:20.000Z"));
    CHECK_EQ(date_compact(ms, false), std::string("20261225"));
    CHECK_EQ(hhmm(ms, false), std::string("0157"));
    CivilTime back = civil_from_ms_utc(ms);
    CHECK_EQ(back.hour, 1);
    CHECK_EQ(back.day, 25);
    CHECK_EQ(iso8601_utc(ms + 123), std::string("2026-12-25T01:57:20.123Z"));
}

TEST(dial_formatting) {
    CHECK_EQ(format_dial_display("13800135621"), std::string("138 0013 5621"));
    // 退格一次：原始输入再删末位 → 11 位格式消失
    CHECK_EQ(format_dial_display("138 0013 562"), std::string("1380013562"));
    CHECK_EQ(sanitize_dial_input("138-0013-5621"), std::string("13800135621"));
    CHECK(is_valid_dial_number("8001"));
    CHECK(!is_valid_dial_number(""));
    CHECK(!is_valid_dial_number("abc"));
    CHECK(!is_valid_dial_number("+"));
    CHECK(is_valid_dial_number("+8613800135621"));
}

TEST(outbound_prefix_rules) {
    CHECK_EQ(apply_outbound_prefix("13800135621", "9"), std::string("913800135621"));
    CHECK_EQ(apply_outbound_prefix("8001", "9"), std::string("8001"));  // 3–6 位分机不加
    CHECK_EQ(apply_outbound_prefix("13800135621", "9"), std::string("913800135621"));
    CHECK_EQ(apply_outbound_prefix("913800135621", "9"), std::string("913800135621"));
    CHECK_EQ(apply_outbound_prefix("+8613800135621", "9"), std::string("+8613800135621"));
}

TEST(internal_call_detection) {
    CHECK(is_internal_call("8002", "pbx"));
    CHECK(!is_internal_call("13800135621", "pbx"));
    CHECK(is_internal_call("13800135621", "intercom"));
}

TEST(caller_ident_and_room_number) {
    CallerIdent ext = parse_caller_ident("8001");
    CHECK(ext.kind == CallerKind::Extension);
    CHECK_EQ(ext.room_number, std::string("8001"));
    CallerIdent two = parse_caller_ident("12");
    CHECK(two.kind == CallerKind::Extension);
    CHECK(two.room_number.empty());  // 少于 3 位不传 room_number
    CallerIdent extl = parse_caller_ident("13800135621");
    CHECK(extl.kind == CallerKind::External);
    CHECK(extl.room_number.empty());
    CallerIdent plus = parse_caller_ident("+8613800135621");
    CHECK(plus.kind == CallerKind::External);
    CallerIdent anon = parse_caller_ident("anonymous");
    CHECK(anon.kind == CallerKind::Unknown);
}

TEST(masking) {
    CHECK_EQ(mask_phone("13800135621"), std::string("138****5621"));
    CHECK_EQ(mask_sensitive_text("身份证310101199001011234银行卡6222021234567890123"),
             std::string("身份证3101**********1234银行卡6222***********0123"));
    CHECK_EQ(mask_sensitive_text("没有敏感数字 12345"), std::string("没有敏感数字 12345"));
}

TEST(duration_format) {
    CHECK_EQ(format_duration(0), std::string("00:00"));
    CHECK_EQ(format_duration(168), std::string("02:48"));
    CHECK_EQ(format_duration(3661), std::string("1:01:01"));
}
