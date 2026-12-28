// SPDX-License-Identifier: GPL-3.0-or-later
// 本地摘要与实时洞察生成测试（PRD 7.2.4 / Q2 本地兜底）
#include <string>
#include <vector>

#include "transcription/summary_generator.h"
#include "transcription/transcript_store.h"

#include "test_harness.h"

using namespace calldesk;

TEST(summary_generator_intent_and_sentiment) {
    // 投诉 + 负面情绪
    {
        std::vector<TranscriptSegment> segs = {
            {0.0, "customer", "你们服务态度太差了，我要投诉你们"},
            {1.0, "ai", "非常抱歉给您带来不好的体验"},
        };
        TranscriptSummary s;
        CHECK(generate_summary(segs, s));
        CHECK_EQ(s.intent, std::string("投诉"));
        CHECK_EQ(s.sentiment, std::string("负面"));
    }
    // 报修 + 漏水关键词
    {
        std::vector<TranscriptSegment> segs = {
            {0.0, "customer", "我家水管漏水了，能不能上门维修"},
        };
        TranscriptSummary s;
        CHECK(generate_summary(segs, s));
        CHECK_EQ(s.intent, std::string("报修"));
        CHECK(!s.follow_ups.empty());
    }
    // 咨询 + 中性
    {
        std::vector<TranscriptSegment> segs = {
            {0.0, "customer", "请问怎么查询订单"},
        };
        TranscriptSummary s;
        CHECK(generate_summary(segs, s));
        CHECK_EQ(s.intent, std::string("咨询"));
    }
    // 正面（谢谢/满意）
    {
        std::vector<TranscriptSegment> segs = {
            {0.0, "customer", "好的，谢谢你们，很满意"},
        };
        TranscriptSummary s;
        CHECK(generate_summary(segs, s));
        CHECK_EQ(s.sentiment, std::string("正面"));
    }
    // 空分段
    {
        TranscriptSummary s;
        CHECK(!generate_summary({}, s));
    }
}

TEST(summary_generator_entity_extraction) {
    std::vector<TranscriptSegment> segs = {
        {0.0, "customer", "帮我查一下工单号 WO-20241234567 的进度，订单号 88421001"},
        {1.0, "customer", "我的手机号是 13800138000，金额是 128.5 元"},
    };
    TranscriptSummary s;
    CHECK(generate_summary(segs, s));
    // 工单号
    bool has_wo = false;
    for (const auto& w : s.work_orders)
        if (w.find("20241234567") != std::string::npos) has_wo = true;
    CHECK(has_wo);
    // 关键信息应包含订单号 88421001 与脱敏电话 138****8000
    std::string kp;
    for (const auto& k : s.key_points) kp += k + "|";
    CHECK(kp.find("88421001") != std::string::npos);
    CHECK(kp.find("138****8000") != std::string::npos);
    CHECK(kp.find("128.5") != std::string::npos);
}

TEST(summary_generator_sentiment_shift) {
    // 开头负面、结尾正面 → sentiment_end 正面
    std::vector<TranscriptSegment> segs;
    for (int i = 0; i < 3; ++i) segs.push_back({static_cast<double>(i), "customer", "太差了 我要投诉"});
    for (int i = 3; i < 6; ++i) segs.push_back({static_cast<double>(i), "customer", "好的 谢谢 解决了 满意"});
    TranscriptSummary s;
    CHECK(generate_summary(segs, s));
    CHECK_EQ(s.sentiment_end, std::string("正面"));
}

TEST(summary_generator_insight_text) {
    // 空
    CHECK(generate_insight_text({}).empty());
    // 有内容：应包含意图与情绪标签
    std::vector<TranscriptSegment> segs = {
        {0.0, "customer", "我要投诉，工单号 WO-20249999 还没处理"},
    };
    const std::string ins = generate_insight_text(segs);
    CHECK(ins.find("意图：") != std::string::npos);
    CHECK(ins.find("投诉") != std::string::npos);
    CHECK(ins.find("情绪：") != std::string::npos);
    CHECK(ins.find("工单") != std::string::npos);
    CHECK(ins.find("20249999") != std::string::npos);
    // 含手机号 → 脱敏展示
    std::vector<TranscriptSegment> segs2 = {
        {0.0, "customer", "回电 13800138000"},
    };
    const std::string ins2 = generate_insight_text(segs2);
    CHECK(ins2.find("13800138000") == std::string::npos);
    CHECK(ins2.find("138****8000") != std::string::npos);
}

TEST(summary_generator_labels) {
    CHECK_EQ(intent_label(0), std::string("咨询"));
    CHECK_EQ(intent_label(4), std::string("投诉"));
    CHECK_EQ(intent_label(7), std::string("其他"));
    CHECK_EQ(sentiment_label(-1), std::string("负面"));
    CHECK_EQ(sentiment_label(0), std::string("中性"));
    CHECK_EQ(sentiment_label(1), std::string("正面"));
}
