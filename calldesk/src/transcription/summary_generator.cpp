// SPDX-License-Identifier: GPL-3.0-or-later
#include "transcription/summary_generator.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <regex>
#include <set>

#include "core/format.h"

namespace calldesk {

namespace {

// 意图分类：0 咨询 1 下单 2 售后 3 报修 4 投诉 5 催单 6 预约 7 其他
struct IntentRule {
    int intent;
    std::vector<std::string> keys;
};

const std::vector<IntentRule>& intent_rules() {
    static const std::vector<IntentRule> rules = {
        {4, {"投诉", "不满", "态度差", "要曝光", "维权", "差评", "太差", "气死", "投诉你"}},
        {3, {"报修", "坏了", "故障", "漏水", "漏电", "无法开机", "维修", "不出水", "冒烟", "漏水了"}},
        {5, {"催单", "催一下", "怎么还没", "还没到", "太慢了", "多久能到", "催发货", "还没发货"}},
        {2, {"退货", "退款", "换货", "售后", "质量问题", "换一个", "退钱", "退了", "换货"}},
        {6, {"预约", "约个时间", "预约时间", "改期", "约一下", "什么时候方便", "约在"}},
        {1, {"下单", "买", "订购", "要一个", "来一份", "订购", "多少钱", "怎么卖", "价格", "优惠"}},
        {0, {"咨询", "想问", "请问", "了解一下", "怎么操作", "怎么用", "能不能", "帮我查", "查询"}},
    };
    return rules;
}

const std::vector<std::string>& positive_words() {
    static const std::vector<std::string> w = {
        "谢谢", "感谢", "满意", "很好", "不错", "好评", "太棒", "辛苦", "解决了", "太好了", "赞",
        "感谢你", "满意了", "可以", "没问题了", "好的谢谢", "效率高", "很快"};
    return w;
}

const std::vector<std::string>& negative_words() {
    static const std::vector<std::string> w = {
        "投诉", "不满", "生气", "失望", "太差", "糟糕", "气死", "差评", "愤怒", "耽误", "不行",
        "受不了", "忍不了", "糟糕透", "太慢", "还不处理", "敷衍", "踢皮球", "态度差", "骂"};
    return w;
}

int classify_intent(const std::string& text) {
    for (const auto& r : intent_rules()) {
        for (const auto& k : r.keys) {
            if (text.find(k) != std::string::npos) return r.intent;
        }
    }
    return 7;  // 其他
}

int score_sentiment(const std::string& text) {
    int score = 0;
    for (const auto& w : positive_words())
        if (text.find(w) != std::string::npos) score += 2;
    for (const auto& w : negative_words())
        if (text.find(w) != std::string::npos) score -= 3;
    return score;
}

int sentiment_of(int score) {
    if (score <= -3) return -1;   // 负面
    if (score >= 3) return 1;     // 正面
    return 0;                     // 中性
}

std::string lower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// 是否全角冒号「：」(UTF-8: EF BC 9A)
bool is_fullwidth_colon(const std::string& s, size_t i) {
    return i + 2 < s.size() && static_cast<unsigned char>(s[i]) == 0xEF &&
           static_cast<unsigned char>(s[i + 1]) == 0xBC &&
           static_cast<unsigned char>(s[i + 2]) == 0x9A;
}

// 提取形如「工单号/订单号 + 分隔 + 编号」或「WO#/工单# + 编号」的实体
void extract_ids(const std::string& text, std::vector<std::string>& work_orders,
                 std::vector<std::string>& orders) {
    static const std::vector<std::string> wo_prefixes = {
        "工单号", "工单编号", "工单", "wo#", "wo #", "wo-", "workorder", "工单 #", "工单#",
    };
    static const std::vector<std::string> order_prefixes = {
        "订单号", "订单编号", "订单", "单号", "order#", "order #", "订单 #",
    };
    const std::string lt = lower(text);
    auto grab = [&](const std::vector<std::string>& prefixes, std::vector<std::string>& out) {
        for (const auto& p : prefixes) {
            const std::string pl = lower(p);
            size_t pos = 0;
            while ((pos = lt.find(pl, pos)) != std::string::npos) {
                size_t i = pos + pl.size();
                // 跳过分隔符（含全角冒号「：」）
                while (i < text.size()) {
                    if (text[i] == ':' || text[i] == '#' || text[i] == ' ' || text[i] == '-' ||
                        text[i] == '_') {
                        ++i;
                        continue;
                    }
                    if (is_fullwidth_colon(text, i)) {
                        i += 3;
                        continue;
                    }
                    break;
                }
                std::string id;
                // 收集紧随其后的字母数字（含连字符），最多 24 位
                while (i < text.size() && id.size() < 24 &&
                       (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '-')) {
                    id.push_back(text[i]);
                    ++i;
                }
                // 至少 4 位且包含数字才视为有效编号
                bool has_digit = std::any_of(id.begin(), id.end(), is_digit);
                if (id.size() >= 4 && has_digit) {
                    out.push_back(id);
                }
                pos = i;
            }
        }
    };
    grab(wo_prefixes, work_orders);
    grab(order_prefixes, orders);
}

// 提取电话号码（11 位 1 开头）
void extract_phones(const std::string& text, std::set<std::string>& phones) {
    for (size_t i = 0; i + 11 <= text.size(); ++i) {
        if (text[i] != '1') continue;
        bool ok = true;
        for (size_t j = 0; j < 11; ++j)
            if (!is_digit(text[i + j])) { ok = false; break; }
        if (ok) phones.insert(text.substr(i, 11));
    }
}

// 提取金额（¥/元 前缀的数字）
void extract_amounts(const std::string& text, std::vector<std::string>& amounts) {
    static const std::regex re("([¥￥]\\s*[0-9]+(?:\\.[0-9]+)?|[0-9]+(?:\\.[0-9]+)?\\s*元)");
    std::sregex_iterator it(text.begin(), text.end(), re), end;
    for (; it != end && amounts.size() < 4; ++it) amounts.push_back(it->str());
}

}  // namespace

std::string intent_label(int intent) {
    switch (intent) {
        case 0: return "咨询";
        case 1: return "下单";
        case 2: return "售后";
        case 3: return "报修";
        case 4: return "投诉";
        case 5: return "催单";
        case 6: return "预约";
        default: return "其他";
    }
}

std::string sentiment_label(int sentiment) {
    if (sentiment < 0) return "负面";
    if (sentiment > 0) return "正面";
    return "中性";
}

bool generate_summary(const std::vector<TranscriptSegment>& segments, TranscriptSummary& summary) {
    if (segments.empty()) return false;

    // 拼接全文（按说话人合并）
    std::string full;
    for (const auto& s : segments) {
        if (!full.empty()) full += " ";
        full += s.text;
    }
    if (full.empty()) return false;

    // 意图：按客户（customer）语段优先，其次全文
    std::string customer_text;
    for (const auto& s : segments)
        if (s.speaker == "customer" || s.speaker == "agent") customer_text += s.text + " ";
    const int intent = classify_intent(customer_text.empty() ? full : customer_text);
    summary.intent = intent_label(intent);

    // 情绪：全文 + 首尾变化
    const int full_score = score_sentiment(full);
    summary.sentiment = sentiment_label(sentiment_of(full_score));

    // 情绪变化：前 1/3 vs 后 1/3
    const size_t third = segments.size() / 3 + (segments.size() % 3 ? 1 : 0);
    std::string head, tail;
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i < third) head += segments[i].text + " ";
        if (i >= segments.size() - third) tail += segments[i].text + " ";
    }
    const int head_score = sentiment_of(score_sentiment(head));
    const int tail_score = sentiment_of(score_sentiment(tail));
    if (tail_score != head_score)
        summary.sentiment_end = sentiment_label(tail_score);

    // 工单/订单/电话/金额提取
    extract_ids(full, summary.work_orders, summary.key_points /* 订单号并入关键信息 */);
    std::vector<std::string> orders;
    // extract_ids 已把订单号写入 key_points，这里单独提取手机号与金额
    std::set<std::string> phones;
    extract_phones(full, phones);
    for (const auto& p : phones) {
        // 排除已作为工单/关键信息存在的过长数字
        summary.key_points.push_back("联系电话 " + mask_phone(p));
    }
    std::vector<std::string> amounts;
    extract_amounts(full, amounts);
    for (const auto& a : amounts) summary.key_points.push_back("涉及金额 " + a);

    // 关键信息去重、限长
    std::vector<std::string> kp;
    std::set<std::string> seen;
    for (const auto& k : summary.key_points) {
        if (k.empty() || seen.count(k)) continue;
        seen.insert(k);
        kp.push_back(k);
        if (kp.size() >= 8) break;
    }
    summary.key_points = kp;

    // 后续动作（规则建议）
    std::vector<std::string> fu;
    if (intent == 4) fu.push_back("客户有投诉情绪，建议优先回访安抚并记录处理结果");
    if (intent == 3) fu.push_back("报修诉求，建议尽快创建工单并安排上门/维修");
    if (intent == 5) fu.push_back("客户催单，建议核实进度并同步预计送达时间");
    if (intent == 2) fu.push_back("售后诉求，建议核对订单并推进退换/退款流程");
    if (intent == 1) fu.push_back("下单意向，建议跟进促成并确认收货信息");
    if (tail_score < 0) fu.push_back("通话后期客户情绪偏负面，建议关注并跟进解决");
    else if (tail_score > 0 && head_score < 0) fu.push_back("客户情绪由负转正，问题或已解决，可回访确认");
    if (fu.empty()) fu.push_back("已记录通话要点，可按需回访确认处理结果");
    summary.follow_ups = fu;

    return true;
}

std::string generate_insight_text(const std::vector<TranscriptSegment>& segments) {
    if (segments.empty()) return "";
    std::string full;
    for (const auto& s : segments) full += s.text + " ";
    if (full.empty()) return "";

    const int intent = classify_intent(full);
    const int score = sentiment_of(score_sentiment(full));

    std::string out = "意图：" + intent_label(intent);
    out += " · 情绪：" + sentiment_label(score);

    // 最近识别的工单/订单号
    std::vector<std::string> wo, ord;
    extract_ids(full, wo, ord);
    if (!wo.empty()) out += " · 工单 " + wo.back();
    else if (!ord.empty()) out += " · 订单 " + ord.back();

    std::set<std::string> phones;
    extract_phones(full, phones);
    if (!phones.empty()) out += " · " + mask_phone(*phones.rbegin());

    return out;
}

}  // namespace calldesk
