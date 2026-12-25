// SPDX-License-Identifier: GPL-3.0-or-later
// 媒体层测试：PCM16 互转与重采样（无漂移）、音频桥（录音双声道/AI 上下行/打断清队列）、
// Mock SIP 引擎音频契约（tap 送帧、向远端注入、静音/上行抑制）。
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "media/audio_bridge.h"
#include "media/pcm_resampler.h"
#include "sip/mock_sip_engine.h"
#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::sip;
using namespace calldesk::media;

namespace {

std::vector<int16_t> const_samples(size_t n, int16_t v) { return std::vector<int16_t>(n, v); }

struct AudioProbe : SipAudioListener {
    std::vector<int16_t> cap;
    std::vector<int16_t> rem;
    int cap_calls = 0;
    int rem_calls = 0;
    void on_sip_capture_audio(const std::string&, const int16_t* pcm, size_t samples) override {
        ++cap_calls;
        cap.insert(cap.end(), pcm, pcm + samples);
    }
    void on_sip_remote_audio(const std::string&, const int16_t* pcm, size_t samples) override {
        ++rem_calls;
        rem.insert(rem.end(), pcm, pcm + samples);
    }
};

Account audio_test_account() {
    Account a;
    a.id = "acc_1";
    a.name = "测试分机";
    a.type = "pbx";
    a.username = "8001";
    a.domain = "pbx.example.com";
    a.server = "sip:pbx.example.com:5060;transport=udp";
    a.reg_expires = 300;
    a.keepalive = 30;
    return a;
}

}  // namespace

TEST(pcm_bytes_and_saturation) {
    const int16_t src[4] = {0, 100, -100, 32767};
    const std::vector<uint8_t> bytes = media::pcm16_to_le_bytes(src, 4);
    CHECK_EQ(bytes.size(), 8u);
    CHECK_EQ(static_cast<int>(bytes[0]), 0);
    CHECK_EQ(static_cast<int>(bytes[3]), 0);
    CHECK_EQ(static_cast<int>(bytes[2]), 100);
    const std::vector<int16_t> back = media::pcm16_from_le_bytes(bytes.data(), bytes.size(), 1);
    CHECK_EQ(back.size(), 4u);
    for (size_t i = 0; i < 4; ++i) CHECK_EQ(back[i], src[i]);

    // 双声道取平均混为单声道
    const int16_t stereo[4] = {100, 300, -100, -300};
    const std::vector<uint8_t> b2 = media::pcm16_to_le_bytes(stereo, 4);
    const std::vector<int16_t> mono = media::pcm16_from_le_bytes(b2.data(), b2.size(), 2);
    CHECK_EQ(mono.size(), 2u);
    CHECK_EQ(mono[0], 200);
    CHECK_EQ(mono[1], -200);

    CHECK_EQ(media::sat_add_i16(30000, 10000), 32767);
    CHECK_EQ(media::sat_add_i16(-30000, -10000), -32768);
    CHECK_EQ(media::sat_add_i16(100, 50), 150);
}

TEST(pcm_resampler_linear_and_streaming) {
    // 8k → 16k 两倍线性插值（首块不足尾样本需下一块补齐）
    media::PcmResampler up(8000, 16000);
    const int16_t in1[4] = {0, 1000, 2000, 3000};
    std::vector<int16_t> out;
    up.process(in1, 4, out);
    CHECK_EQ(out.size(), 7u);
    const int expect1[7] = {0, 500, 1000, 1500, 2000, 2500, 3000};
    for (size_t i = 0; i < out.size(); ++i) CHECK_EQ(out[i], expect1[i]);
    const int16_t in2[1] = {4000};
    out.clear();
    up.process(in2, 1, out);
    CHECK_EQ(out.size(), 2u);
    CHECK_EQ(out[0], 3500);
    CHECK_EQ(out[1], 4000);

    // 16k → 8k 取偶数位置采样
    media::PcmResampler down(16000, 8000);
    std::vector<int16_t> ramp(160);
    for (size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<int16_t>(i * 10);
    std::vector<int16_t> d;
    down.process(ramp.data(), ramp.size(), d);
    CHECK_EQ(d.size(), 80u);
    for (size_t i = 0; i < d.size(); ++i) CHECK_EQ(d[i], ramp[i * 2]);

    // 分块与整块输出一致（相位跨块连续，无漂移）
    media::PcmResampler whole(16000, 8000);
    media::PcmResampler chunked(16000, 8000);
    std::vector<int16_t> big(960);
    for (size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<int16_t>(8000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 *
                                                        static_cast<double>(i) / 16000.0));
    }
    std::vector<int16_t> out_whole;
    whole.process(big.data(), big.size(), out_whole);
    std::vector<int16_t> out_chunked;
    for (size_t off = 0; off < big.size(); off += 320) {
        chunked.process(big.data() + off, 320, out_chunked);
    }
    CHECK_EQ(out_whole.size(), 480u);
    CHECK_EQ(out_chunked.size(), out_whole.size());
    for (size_t i = 0; i < std::min(out_whole.size(), out_chunked.size()); ++i) {
        CHECK_EQ(out_chunked[i], out_whole[i]);
    }

    // 1 秒 16k → 8k：输出长度稳定 8000（无累计漂移）
    media::PcmResampler sec(16000, 8000);
    std::vector<int16_t> sec_out;
    std::vector<int16_t> block(1600, 123);
    for (int i = 0; i < 10; ++i) sec.process(block.data(), block.size(), sec_out);
    CHECK(sec_out.size() >= 7999u && sec_out.size() <= 8001u);
}

TEST(audio_bridge_recording_pairing_and_ai_mix) {
    media::AudioBridgeConfig cfg;
    cfg.call_rate = 16000;
    cfg.ai_up_rate = 16000;
    cfg.ai_down_rate = 8000;
    cfg.frame_ms = 20;
    media::AudioBridge bridge(cfg);

    // 本地麦（100）+ 远端客户（200）配对成左右声道
    const auto mic = const_samples(320, 100);
    const auto remote = const_samples(320, 200);
    bridge.on_capture(mic.data(), mic.size());
    bridge.on_remote(remote.data(), remote.size());
    auto out = bridge.pump();
    CHECK_EQ(out.rec_left.size(), 320u);
    CHECK_EQ(out.rec_right.size(), 320u);
    CHECK_EQ(out.rec_left[0], 100);
    CHECK_EQ(out.rec_right[0], 200);
    CHECK(out.playback.empty());
    CHECK_EQ(out.uplink.size(), 1u);  // 320 采样 @16k = 20 ms 一帧

    // AI 下行 8 kHz（50）→ 重采样 16 kHz：既注入远端也混入录音左声道（坐席/AI 侧）
    const auto tts8k = const_samples(160, 50);
    bridge.on_ai_downlink(tts8k.data(), tts8k.size(), 8000);
    bridge.on_ai_downlink(tts8k.data(), tts8k.size(), 8000);
    bridge.on_capture(mic.data(), mic.size());
    bridge.on_remote(remote.data(), remote.size());
    out = bridge.pump();
    CHECK(out.playback.size() >= 600u);
    for (const int16_t v : out.playback) CHECK_EQ(v, 50);
    CHECK_EQ(out.rec_left.size(), 320u);
    CHECK_EQ(out.rec_left[0], 150);
    CHECK_EQ(out.rec_left[319], 150);
    CHECK_EQ(out.rec_right[0], 200);

    // 下行注入被 pump 一次性取空
    auto out2 = bridge.pump();
    CHECK(out2.playback.empty());
}

TEST(audio_bridge_uplink_framing) {
    {
        media::AudioBridgeConfig cfg;
        cfg.ai_up_rate = 16000;
        cfg.frame_ms = 20;
        media::AudioBridge bridge(cfg);
        std::vector<int16_t> remote(1600);
        for (size_t i = 0; i < remote.size(); ++i) remote[i] = static_cast<int16_t>(i % 1000);
        bridge.on_remote(remote.data(), remote.size());
        auto out = bridge.pump();
        CHECK_EQ(out.uplink.size(), 5u);
        for (const auto& f : out.uplink) CHECK_EQ(f.size(), 640u);  // 320 采样 × 2 字节
        const std::vector<int16_t> f0 = media::pcm16_from_le_bytes(out.uplink[0].data(),
                                                                   out.uplink[0].size(), 1);
        CHECK_EQ(f0.size(), 320u);
        CHECK_EQ(f0[0], 0);
        CHECK_EQ(f0[319], 319);
    }
    {
        // 上行配置 8 kHz：16k 客户音频降采样后按 20 ms（160 采样 = 320 字节）切帧
        media::AudioBridgeConfig cfg;
        cfg.ai_up_rate = 8000;
        cfg.frame_ms = 20;
        media::AudioBridge bridge(cfg);
        std::vector<int16_t> remote(1600);
        for (size_t i = 0; i < remote.size(); ++i) remote[i] = static_cast<int16_t>(i);
        bridge.on_remote(remote.data(), remote.size());
        auto out = bridge.pump();
        CHECK_EQ(out.uplink.size(), 5u);
        for (const auto& f : out.uplink) CHECK_EQ(f.size(), 320u);
        const std::vector<int16_t> f0 = media::pcm16_from_le_bytes(out.uplink[0].data(),
                                                                   out.uplink[0].size(), 1);
        CHECK_EQ(f0[0], 0);
        CHECK_EQ(f0[1], 2);
    }
    {
        // 40 ms 帧长：640 采样/帧
        media::AudioBridgeConfig cfg;
        cfg.ai_up_rate = 16000;
        cfg.frame_ms = 40;
        media::AudioBridge bridge(cfg);
        const auto remote = const_samples(1600, 7);
        bridge.on_remote(remote.data(), remote.size());
        auto out = bridge.pump();
        CHECK_EQ(out.uplink.size(), 2u);
        for (const auto& f : out.uplink) CHECK_EQ(f.size(), 1280u);
    }
}

TEST(audio_bridge_flush_and_discard) {
    media::AudioBridge bridge;
    const auto tts8k = const_samples(160, 77);
    bridge.on_ai_downlink(tts8k.data(), tts8k.size(), 8000);
    CHECK(bridge.playback_pending() > 0u);
    bridge.flush_ai();
    CHECK_EQ(bridge.playback_pending(), 0u);
    // flush 后录音左声道不再混入 AI 音频
    const auto mic = const_samples(320, 100);
    const auto remote = const_samples(320, 200);
    bridge.on_capture(mic.data(), mic.size());
    bridge.on_remote(remote.data(), remote.size());
    auto out = bridge.pump();
    CHECK(out.playback.empty());
    CHECK_EQ(out.rec_left[0], 100);
    CHECK_EQ(out.rec_right[0], 200);

    // discard_pending：保持/转接中丢弃 tap 缓冲，恢复后不突发
    bridge.on_capture(mic.data(), mic.size());
    bridge.on_remote(remote.data(), remote.size());
    CHECK(bridge.capture_pending() > 0u);
    bridge.discard_pending();
    CHECK_EQ(bridge.capture_pending(), 0u);
    CHECK_EQ(bridge.remote_pending(), 0u);
    CHECK_EQ(bridge.uplink_pending(), 0u);
    auto after = bridge.pump();
    CHECK(after.rec_left.empty());
    CHECK(after.uplink.empty());
}

TEST(mock_sip_engine_audio_contract) {
    MockSipEngine engine;
    AudioProbe probe;
    engine.set_audio_listener(&probe);
    engine.tick(0);
    engine.upsert_account(audio_test_account(), "pw");
    engine.tick(20);
    engine.tick(40);
    const std::string cid = engine.incoming_call("acc_1", "13800135621", "8001");
    CHECK(!cid.empty());
    CHECK(engine.answer(cid));
    CHECK(engine.call(cid)->state == CallState::Connected);

    // tap 送帧 → 监听者按 16 kHz 单声道收到
    const auto mic = const_samples(320, 111);
    const auto remote = const_samples(160, 222);
    CHECK(engine.simulate_capture_audio(cid, mic.data(), mic.size()));
    CHECK(engine.simulate_remote_audio(cid, remote.data(), remote.size()));
    CHECK_EQ(probe.cap_calls, 1);
    CHECK_EQ(probe.rem_calls, 1);
    CHECK_EQ(probe.cap.size(), 320u);
    CHECK_EQ(probe.rem.size(), 160u);
    CHECK_EQ(probe.cap[0], 111);
    CHECK_EQ(probe.rem[0], 222);

    // 向远端注入：仅接通态可注入；flush 清空队列
    const auto tts = const_samples(320, 55);
    CHECK(engine.push_remote_audio(cid, tts.data(), tts.size()));
    CHECK(engine.push_remote_audio(cid, tts.data(), tts.size()));
    CHECK_EQ(engine.injected_audio().size(), 640u);
    CHECK_EQ(engine.injected_audio_calls(), 2);
    engine.flush_remote_audio(cid);
    CHECK(engine.injected_audio().empty());
    CHECK_EQ(engine.flush_remote_audio_count(), 1);

    // 保持期间不注入、不接收 tap 模拟
    CHECK(engine.set_hold(cid, true));
    CHECK(!engine.push_remote_audio(cid, tts.data(), tts.size()));
    CHECK(!engine.simulate_remote_audio(cid, remote.data(), remote.size()));
    CHECK(engine.set_hold(cid, false));

    // 上行抑制与用户静音为独立状态
    engine.set_uplink_suppressed(cid, true);
    CHECK(engine.uplink_suppressed());
    CHECK(engine.set_mute(cid, true));
    CHECK(engine.call(cid)->muted);
    engine.set_uplink_suppressed(cid, false);
    CHECK(!engine.uplink_suppressed());
}

TEST(audio_bridge_levels) {
    AudioBridge bridge{};
    CHECK_EQ(pcm_rms_level(nullptr, 0), 0.0f);
    // 满幅 1 kHz 正弦 RMS≈23170 → 电平≈1.0；半幅 → ≈0.5
    std::vector<int16_t> full(1600), half(1600), silence(1600, 0);
    for (size_t i = 0; i < full.size(); ++i) {
        const double s = std::sin(2.0 * 3.14159265358979323846 * 1000.0 * i / 16000.0);
        full[i] = static_cast<int16_t>(32000.0 * s);
        half[i] = static_cast<int16_t>(16000.0 * s);
    }
    const float lvl_full = pcm_rms_level(full.data(), full.size());
    const float lvl_half = pcm_rms_level(half.data(), half.size());
    CHECK(lvl_full > 0.93f && lvl_full <= 1.0f);
    CHECK(lvl_half > 0.46f && lvl_half < 0.54f);
    CHECK_EQ(pcm_rms_level(silence.data(), silence.size()), 0.0f);

    CHECK_EQ(bridge.levels().microphone, 0.0f);
    bridge.on_capture(half.data(), half.size());
    CHECK(bridge.levels().microphone > 0.45f && bridge.levels().microphone < 0.55f);
    CHECK_EQ(bridge.levels().remote, 0.0f);
    bridge.on_remote(full.data(), 800);
    CHECK(bridge.levels().remote > 0.4f);
    bridge.on_ai_downlink(half.data(), 800, 8000);
    CHECK(bridge.levels().ai > 0.45f && bridge.levels().ai < 0.55f);
    // 打断清空 AI 播报电平
    bridge.flush_ai();
    CHECK_EQ(bridge.levels().ai, 0.0f);
    CHECK(bridge.levels().microphone > 0.0f);  // 其他路不受影响
    // 新通话 reset 清空全部电平
    bridge.reset();
    CHECK_EQ(bridge.levels().microphone, 0.0f);
    CHECK_EQ(bridge.levels().remote, 0.0f);
}

TEST(mock_sip_dtmf_and_audio_devices) {
    MockSipEngine engine;
    engine.tick(0);
    engine.upsert_account(audio_test_account(), "pw");
    engine.tick(20);
    engine.tick(40);
    const std::string cid = engine.incoming_call("acc_1", "13800135621", "8001");
    CHECK(engine.answer(cid));

    // DTMF：仅接通态、合法字符（小写 a-d 归一为大写），记录按通话保存
    CHECK(engine.send_dtmf(cid, "12#a0*D"));
    CHECK_EQ(engine.sent_dtmf().size(), 1u);
    CHECK_EQ(engine.sent_dtmf()[0].first, cid);
    CHECK_EQ(engine.sent_dtmf()[0].second, std::string("12#A0*D"));
    CHECK(!engine.send_dtmf(cid, ""));
    CHECK(!engine.send_dtmf(cid, "12x"));
    CHECK(!engine.send_dtmf(cid, std::string(33, '1')));
    CHECK(!engine.send_dtmf("no-such-call", "1"));
    CHECK(engine.set_hold(cid, true));
    CHECK(!engine.send_dtmf(cid, "1"));  // 保持态不发送
    CHECK(engine.set_hold(cid, false));
    CHECK_EQ(engine.sent_dtmf().size(), 1u);

    // 音频设备枚举/选择
    const auto devs = engine.audio_devices();
    CHECK_EQ(devs.size(), 4u);
    CHECK(devs[0].is_default && devs[0].has_input && devs[0].has_output);
    CHECK_EQ(engine.selected_input_device(), std::string("default"));
    std::string err;
    CHECK(engine.apply_audio_devices("0", "1", &err));
    CHECK_EQ(engine.selected_input_device(), std::string("0"));
    CHECK_EQ(engine.selected_output_device(), std::string("1"));
    err.clear();
    CHECK(!engine.apply_audio_devices("9", "default", &err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!engine.apply_audio_devices("default", "0", &err));  // 0 号仅输入，不可作输出
    CHECK_EQ(engine.selected_input_device(), std::string("0"));  // 失败不改变原选择
    CHECK(engine.apply_audio_devices("", "", &err));
    CHECK_EQ(engine.selected_input_device(), std::string("default"));
    CHECK_EQ(engine.selected_output_device(), std::string("default"));

    // 设备回环自检：3 s 后完成并给出模拟输入电平
    CHECK(engine.start_audio_test(3000));
    CHECK(engine.audio_test_result().state == AudioTestState::Running);
    CHECK(!engine.start_audio_test(3000));  // 运行中防重入
    engine.tick(1000);
    CHECK(engine.audio_test_result().state == AudioTestState::Running);
    engine.tick(3100);
    const auto tr = engine.audio_test_result();
    CHECK(tr.state == AudioTestState::Done);
    CHECK_EQ(tr.input_level_permille, 412);
    CHECK(tr.output_played);
    CHECK(engine.start_audio_test(500));
    engine.tick(4000);
    CHECK(engine.audio_test_result().state == AudioTestState::Done);
}
