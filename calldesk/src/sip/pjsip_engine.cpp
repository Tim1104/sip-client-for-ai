// SPDX-License-Identifier: GPL-3.0-or-later
// 真实 SIP 引擎：PJSIP 2.14+ / pjsua2 封装（GPLv2-or-later）。
// 线程模型：
//   - pjsua 回调线程只做「收集事件并投递到队列」，不修改业务状态；
//   - 主线程在 tick() 中排空队列并回调 SipEventListener（与 CallManager 单线程约定一致）；
//   - 账号注册状态由注册回调直接写入（带互斥锁 + 条件变量），供 test_connection 阻塞等待。
#include "sip/pjsip_engine.h"

#include <pjsua2.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/crypto.h"
#include "core/format.h"
#include "core/rules/config_rules.h"
#include "sip/account_rules.h"

namespace calldesk::sip {
namespace {

int64_t wall_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    if (!v) return false;
    return std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0 || std::strcmp(v, "TRUE") == 0;
}

bool net_debug() {
    static const bool on = env_flag("CALLDESK_NET_DEBUG");
    return on;
}

void sip_log(const char* fmt, ...) {
    if (!net_debug()) return;
    va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "[sip] ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
}

// 从 "Name" <sip:user@host;param> / sip:user@host 中提取 user 部分
std::string uri_user(const std::string& uri) {
    std::string u = uri;
    const size_t lt = u.find('<');
    const size_t gt = u.find('>');
    if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
        u = u.substr(lt + 1, gt - lt - 1);
    }
    const size_t colon = u.find(':');
    if (colon != std::string::npos &&
        (u.compare(0, 4, "sip:") == 0 || u.compare(0, 5, "sips:") == 0)) {
        u = u.substr(colon + 1);
    }
    const size_t at = u.find('@');
    if (at != std::string::npos) u = u.substr(0, at);
    const size_t semi = u.find(';');
    if (semi != std::string::npos) u = u.substr(0, semi);
    return u;
}

std::string build_target_uri(const Account& acc, const std::string& user_or_uri) {
    const std::string t = rules::trim(user_or_uri);
    if (t.rfind("sip:", 0) == 0 || t.rfind("sips:", 0) == 0) return t;
    const SignalTarget srv = resolve_server_target(acc);
    std::string domain = rules::trim(acc.domain);
    if (domain.empty()) domain = srv.host;
    if (domain.empty()) domain = "localhost";
    return "sip:" + t + "@" + domain;
}

}  // namespace

// 前向声明：pjsua2 适配对象（定义在 Impl 之后）
struct PjsipAccount;
struct PjsipCall;

namespace {

struct AccountEntry {
    std::string id;
    Account cfg;
    PjsipAccount* acc = nullptr;
    RegRuntime reg;
    int generation = 0;
    int reg_rtt_ms = -1;
    // 主线程通知去重
    RegRuntime notified;
    bool has_notified = false;
};

struct ConsultEntry {
    std::string primary_id;
    std::string target;
    PjsipCall* call = nullptr;
    CallState state = CallState::Idle;
    int sip_code = 0;
    bool active = false;
};

struct CallEntry {
    std::string id;
    PjsipCall* call = nullptr;
    CallInfo info;
    std::string account_id;
    bool held = false;
    bool ended_decremented = false;
    bool retired = false;
};

struct Event {
    enum class Kind { Incoming, CallState, Consult, Transfer };
    Kind kind = Kind::Incoming;
    std::string call_id;
    std::string account_id;
    CallInfo info;
    PjsipCall* new_call = nullptr;
    CallState consult_state = CallState::Idle;
    int sip_code = 0;
    std::string target;
    TransferOutcome outcome = TransferOutcome::None;
};

// ---- 媒体音频端口（pjmedia 会议桥 16 kHz 单声道 PCM16，PRD 7.2.3 / 7.3.10）----
constexpr unsigned kConfClockRate = 16000;
constexpr size_t kTapMaxPendingSamples = static_cast<size_t>(kConfClockRate) * 2;  // 2 s

pj::MediaFormatAudio make_audio_port_format() {
    pj::MediaFormatAudio fmt;
    fmt.type = PJMEDIA_TYPE_AUDIO;
    fmt.clockRate = kConfClockRate;
    fmt.channelCount = 1;
    fmt.bitsPerSample = 16;
    fmt.frameTimeUsec = 20000;
    return fmt;
}

// 收集型端口：接收会议桥混音后的 20 ms PCM（本地麦或远端客户），由主线程 tick 取走
class TapSinkPort : public pj::AudioMediaPort {
public:
    void onFrameReceived(pj::MediaFrame& frame) override {
        if (frame.size < 2) return;
        const size_t n = frame.size / 2;
        std::lock_guard<std::mutex> lk(mtx_);
        if (frame.type == PJMEDIA_FRAME_TYPE_AUDIO && frame.buf.size() >= frame.size) {
            const int16_t* p = reinterpret_cast<const int16_t*>(frame.buf.data());
            pending_.insert(pending_.end(), p, p + n);
        } else {
            // 静音/空帧：补零推进时间轴，保持录音左右声道对齐与 AI 连续流
            pending_.insert(pending_.end(), n, 0);
        }
        if (pending_.size() > kTapMaxPendingSamples) {
            pending_.erase(pending_.begin(),
                           pending_.begin() + (pending_.size() - kTapMaxPendingSamples));
        }
    }
    void take(std::vector<int16_t>& out) {
        std::lock_guard<std::mutex> lk(mtx_);
        out.insert(out.end(), pending_.begin(), pending_.end());
        pending_.clear();
    }
    void clear() {
        std::lock_guard<std::mutex> lk(mtx_);
        pending_.clear();
    }

private:
    std::mutex mtx_;
    std::vector<int16_t> pending_;
};

// 注入型端口：按会议桥 20 ms 节奏从队列取 AI TTS 发往通话；队列空输出空帧（静音）
class InjectSourcePort : public pj::AudioMediaPort {
public:
    void push(const int16_t* pcm, size_t n) {
        if (!pcm || n == 0) return;
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.insert(queue_.end(), pcm, pcm + n);
        if (queue_.size() > kMaxQueueSamples) {
            queue_.erase(queue_.begin(), queue_.begin() + (queue_.size() - kMaxQueueSamples));
        }
    }
    void flush() {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.clear();
        primed_ = false;
    }
    void onFrameRequested(pj::MediaFrame& frame) override {
        const size_t cap_samples = frame.size / 2;
        if (cap_samples == 0) {
            frame.type = PJMEDIA_FRAME_TYPE_NONE;
            frame.buf.clear();
            return;
        }
        std::lock_guard<std::mutex> lk(mtx_);
        if (!primed_) {
            if (queue_.size() < cap_samples) {
                // 未起播且不足一帧：先输出空帧，攒够一帧再起播（降低起播顿挫）
                frame.type = PJMEDIA_FRAME_TYPE_NONE;
                frame.buf.clear();
                return;
            }
            primed_ = true;
        }
        std::vector<int16_t> out(cap_samples, 0);
        const size_t take = std::min(cap_samples, queue_.size());
        for (size_t i = 0; i < take; ++i) out[i] = queue_[i];
        queue_.erase(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(take));
        if (queue_.empty()) primed_ = false;
        frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
        frame.buf.resize(cap_samples * sizeof(int16_t));
        std::memcpy(frame.buf.data(), out.data(), cap_samples * sizeof(int16_t));
    }

private:
    static constexpr size_t kMaxQueueSamples = static_cast<size_t>(kConfClockRate) * 4;  // 4 s 上限
    std::mutex mtx_;
    std::deque<int16_t> queue_;
    bool primed_ = false;
};

// 测试音源：设备自检时向扬声器输出 1 kHz 正弦（16 kHz 单声道，约 -12 dBFS）
class ToneSourcePort : public pj::AudioMediaPort {
public:
    void onFrameRequested(pj::MediaFrame& frame) override {
        const size_t cap_samples = frame.size / 2;
        if (cap_samples == 0) {
            frame.type = PJMEDIA_FRAME_TYPE_NONE;
            frame.buf.clear();
            return;
        }
        std::vector<int16_t> out(cap_samples);
        for (size_t i = 0; i < cap_samples; ++i) {
            out[i] = static_cast<int16_t>(8192.0 * std::sin(2.0 * 3.14159265358979323846 * 1000.0 *
                                                             static_cast<double>(phase_) / kConfClockRate));
            phase_ = (phase_ + 1) % static_cast<unsigned>(kConfClockRate);
        }
        frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
        frame.buf.resize(cap_samples * sizeof(int16_t));
        std::memcpy(frame.buf.data(), out.data(), cap_samples * sizeof(int16_t));
    }

private:
    unsigned phase_ = 0;
};

// 单通话的媒体端口集合（由 PjsipCall 持有；handle_media_state 在 pjsua 线程创建/接线）
struct CallAudio {
    TapSinkPort* cap_port = nullptr;       // 本地麦 tap → 录音左声道
    TapSinkPort* rem_port = nullptr;       // 远端客户 tap → 录音右声道 / AI 上行
    InjectSourcePort* inj_port = nullptr;  // AI TTS → 通话媒体
    pj::AudioMedia aud_med;                // 通话媒体
    pj::AudioMedia cap_dev;                // 采集设备（麦克风）
    pj::AudioMedia play_dev;               // 播放设备（扬声器）
    bool wired = false;
};

}  // namespace

struct PjsipEngine::Impl {
    pj::Endpoint* ep = nullptr;
    bool ready = false;
    bool audio_enabled = true;
    SipEventListener* listener = nullptr;
    SipAudioListener* audio_listener = nullptr;
    int64_t now_ms = 0;
    int call_counter = 0;

    std::mutex reg_mtx;
    std::condition_variable reg_cv;
    std::map<std::string, std::shared_ptr<AccountEntry>> accounts;  // guarded by reg_mtx

    std::mutex ev_mtx;
    std::deque<Event> events;

    std::mutex retired_mtx;
    std::vector<PjsipCall*> retired_calls;
    std::vector<PjsipAccount*> retired_accounts;

    // 以下仅主线程访问
    std::map<std::string, CallEntry> calls;
    std::map<std::string, ConsultEntry> consults;
    std::map<int, int> transport_ids;  // (int)Transport -> pjsua transport id
    std::atomic<int> active_primary{0};

    // 音频设备选择与回环自检（仅主线程访问）
    struct DeviceTest {
        bool active = false;
        int64_t end_ms = 0;
        ToneSourcePort* tone = nullptr;
        TapSinkPort* tap = nullptr;
        pj::AudioMedia play_dev;
        pj::AudioMedia cap_dev;
        bool wired = false;
        SipAudioTestResult result;
    };
    DeviceTest audio_test;
    std::string sel_input = "default";
    std::string sel_output = "default";

    bool init();
    void shutdown();

    void post(Event&& ev);
    void process_events();
    void handle_event(Event& ev);
    void notify_reg_changes();
    void cleanup_calls();

    void handle_reg_state(const std::string& account_id, const pj::OnRegStateParam& prm);
    void handle_incoming_call(PjsipAccount* pa, pj::OnIncomingCallParam& prm);
    void handle_call_state(PjsipCall* call, pj::OnCallStateParam& prm);
    void handle_media_state(PjsipCall* call);
    void handle_transfer_status(PjsipCall* call, const pj::OnCallTransferStatusParam& prm);

    // 媒体音频：接线 / 释放 / 上行门控 / 主线程取帧
    void wire_call_audio(PjsipCall* call);
    void release_call_audio(PjsipCall* call);
    void update_uplink(PjsipCall* call);
    void drain_audio();
    void poll_audio_test();
    void release_audio_test();

    std::shared_ptr<AccountEntry> find_account(const std::string& id);
    CallEntry* find_call(const std::string& id);
    bool pjsua_call_op(const std::string& id, int op);
    std::string new_call_id();
    void retire_call(PjsipCall* call);
    void emit_call_state(CallEntry& entry);
    void unhold_primary(CallEntry& entry);
    std::string domain_for(const Account& acc);
};

struct PjsipAccount : public pj::Account {
    PjsipEngine::Impl* impl = nullptr;
    std::string account_id;

    PjsipAccount() = default;

    void onRegState(pj::OnRegStateParam& prm) override {
        if (impl) impl->handle_reg_state(account_id, prm);
    }
    void onIncomingCall(pj::OnIncomingCallParam& prm) override {
        if (impl) impl->handle_incoming_call(this, prm);
    }
};

struct PjsipCall : public pj::Call {
    PjsipEngine::Impl* impl = nullptr;
    std::string internal_id;
    std::string account_id;
    std::string dialed_number;  // 呼出目标（带前缀）或来电主叫
    std::string local_user;     // 本机被叫分机号
    bool incoming = false;
    bool consult = false;
    std::string primary_id;
    std::mutex mtx;
    std::string transfer_target;
    std::atomic<CallAudio*> audio{nullptr};  // 媒体端口（handle_media_state 在 pjsua 线程创建）
    std::atomic<bool> muted{false};      // 用户静音：仅断开上行 RTP，录音 tap 仍保留本地麦
    std::atomic<bool> suppressed{false}; // AI 接管期间抑制本地上行

    PjsipCall(pj::Account& acc, int call_id = PJSUA_INVALID_ID) : pj::Call(acc, call_id) {}
    ~PjsipCall() override {
        if (impl && audio.load()) impl->release_call_audio(this);
    }

    void onCallState(pj::OnCallStateParam& prm) override {
        if (impl) impl->handle_call_state(this, prm);
    }
    void onCallMediaState(pj::OnCallMediaStateParam&) override {
        if (impl) impl->handle_media_state(this);
    }
    void onCallTransferStatus(pj::OnCallTransferStatusParam& prm) override {
        if (impl) impl->handle_transfer_status(this, prm);
    }
};

// ---------------- Impl：初始化 / 关闭 ----------------

bool PjsipEngine::Impl::init() {
    audio_enabled = !env_flag("CALLDESK_SIP_NO_AUDIO");
    try {
        ep = new pj::Endpoint();
        ep->libCreate();
        pj::EpConfig cfg;
        cfg.uaConfig.maxCalls = 8;
        cfg.uaConfig.threadCnt = 1;
        cfg.uaConfig.mainThreadOnly = false;
        cfg.uaConfig.userAgent = std::string("CallDesk-AI/") + CALLDESK_VERSION;
        const int log_level = net_debug() ? 4 : 1;
        cfg.logConfig.level = static_cast<unsigned>(log_level);
        cfg.logConfig.consoleLevel = static_cast<unsigned>(log_level);
        cfg.logConfig.filename.clear();  // 不落日志文件（避免报文/凭证泄漏）
        cfg.logConfig.msgLogging = 0;
        cfg.medConfig.clockRate = 16000;
        cfg.medConfig.threadCnt = 1;
        cfg.medConfig.quality = 5;
        ep->libInit(cfg);

        pj::TransportConfig tc;
        tc.port = 0;
        try {
            const int udp = ep->transportCreate(PJSIP_TRANSPORT_UDP, tc);
            transport_ids[static_cast<int>(Transport::Udp)] = udp;
            sip_log("transport udp id=%d", udp);
        } catch (pj::Error& e) {
            sip_log("transport udp failed: %s", e.info().c_str());
        }
        try {
            const int tcp = ep->transportCreate(PJSIP_TRANSPORT_TCP, tc);
            transport_ids[static_cast<int>(Transport::Tcp)] = tcp;
            sip_log("transport tcp id=%d", tcp);
        } catch (pj::Error& e) {
            sip_log("transport tcp failed: %s", e.info().c_str());
        }
        try {
            const int tls = ep->transportCreate(PJSIP_TRANSPORT_TLS, tc);
            transport_ids[static_cast<int>(Transport::Tls)] = tls;
            sip_log("transport tls id=%d", tls);
        } catch (pj::Error& e) {
            sip_log("transport tls failed: %s", e.info().c_str());
        }

        ep->libStart();
        if (!audio_enabled) {
            // 无声卡环境（联调/CI）：禁用 pjsua 声卡，信令与编解码仍正常
            pjsua_set_no_snd_dev();
        }
        ready = true;
        sip_log("pjsua started");
        return true;
    } catch (pj::Error& e) {
        std::fprintf(stderr, "[sip] pjsua init failed: %s\n", e.info().c_str());
        ready = false;
        if (ep) {
            try {
                ep->libDestroy();
            } catch (...) {
            }
            delete ep;
            ep = nullptr;
        }
        return false;
    }
}

void PjsipEngine::Impl::shutdown() {
    if (!ep) {
        ready = false;
        return;
    }
    if (ready) {
        try {
            ep->hangupAllCalls();
        } catch (...) {
        }
        // 注销并释放账号（先取出，避免回调并发访问）
        {
            std::lock_guard<std::mutex> lk(reg_mtx);
            for (auto& kv : accounts) {
                if (kv.second->acc) {
                    // 不显式注销：Account 析构会 shutdown()（内部注销并删除账号），避免 PJSIP_EBUSY
                    retired_accounts.push_back(kv.second->acc);
                    kv.second->acc = nullptr;
                }
            }
            accounts.clear();
        }
        // 释放 pjsua2 包装对象（已结束的通话 + 咨询通话）
        release_audio_test();
        std::lock_guard<std::mutex> lk(retired_mtx);
        for (auto& kv : calls) {
            if (kv.second.call) {
                release_call_audio(kv.second.call);
                retired_calls.push_back(kv.second.call);
                kv.second.call = nullptr;
            }
        }
        for (auto& kv : consults) {
            if (kv.second.call) {
                release_call_audio(kv.second.call);
                retired_calls.push_back(kv.second.call);
                kv.second.call = nullptr;
            }
        }
        calls.clear();
        consults.clear();
        for (PjsipCall* c : retired_calls) delete c;
        retired_calls.clear();
        for (PjsipAccount* a : retired_accounts) delete a;
        retired_accounts.clear();
        try {
            ep->libDestroy();
        } catch (...) {
        }
    }
    delete ep;
    ep = nullptr;
    ready = false;
    sip_log("pjsua stopped");
}

// ---------------- Impl：工具 ----------------

void PjsipEngine::Impl::post(Event&& ev) {
    std::lock_guard<std::mutex> lk(ev_mtx);
    events.push_back(std::move(ev));
}

std::shared_ptr<AccountEntry> PjsipEngine::Impl::find_account(const std::string& id) {
    std::lock_guard<std::mutex> lk(reg_mtx);
    auto it = accounts.find(id);
    return it == accounts.end() ? nullptr : it->second;
}

CallEntry* PjsipEngine::Impl::find_call(const std::string& id) {
    auto it = calls.find(id);
    return it == calls.end() ? nullptr : &it->second;
}

std::string PjsipEngine::Impl::new_call_id() {
    char buf[16];
    unsigned v = 0x9f3a2e71u ^ (static_cast<unsigned>(++call_counter) * 2654435761u);
    std::snprintf(buf, sizeof(buf), "c-%08x", v & 0xffffffffu);
    std::string id = buf;
    while (calls.count(id) || consults.count(id)) {
        std::snprintf(buf, sizeof(buf), "c-%08x", (v + 1u + static_cast<unsigned>(call_counter)) & 0xffffffffu);
        id = buf;
        ++call_counter;
    }
    return id;
}

std::string PjsipEngine::Impl::domain_for(const Account& acc) {
    const SignalTarget srv = resolve_server_target(acc);
    std::string domain = rules::trim(acc.domain);
    if (domain.empty()) domain = srv.host;
    if (domain.empty()) domain = "localhost";
    return domain;
}

void PjsipEngine::Impl::retire_call(PjsipCall* call) {
    if (!call) return;
    std::lock_guard<std::mutex> lk(retired_mtx);
    retired_calls.push_back(call);
}

void PjsipEngine::Impl::emit_call_state(CallEntry& entry) {
    if (listener) listener->on_call_state_changed(entry.info);
}

void PjsipEngine::Impl::unhold_primary(CallEntry& entry) {
    if (!entry.held || !entry.call) return;
    try {
        pj::CallOpParam op(true);
        op.opt.flag = PJSUA_CALL_UNHOLD;
        entry.call->reinvite(op);
    } catch (pj::Error& e) {
        sip_log("unhold failed: %s", e.info().c_str());
    }
    entry.held = false;
    if (entry.info.state == CallState::Held) {
        entry.info.state = CallState::Connected;
        emit_call_state(entry);
    }
}

// ---------------- Impl：pjsua 回调（PJSIP 线程） ----------------

void PjsipEngine::Impl::handle_reg_state(const std::string& account_id,
                                         const pj::OnRegStateParam& prm) {
    {
        std::lock_guard<std::mutex> lk(reg_mtx);
        auto it = accounts.find(account_id);
        if (it == accounts.end()) return;
        auto& entry = *it->second;
        RegRuntime& r = entry.reg;
        const int code = static_cast<int>(prm.code);
        r.expires = static_cast<int>(prm.expiration);
        r.reason = prm.reason;
        if (code >= 200 && code < 300) {
            if (prm.expiration == 0) {
                r.state = RegState::Disabled;
                r.code = code;
                r.last_error.clear();
            } else {
                r.state = RegState::Registered;
                r.code = code;
                r.last_error.clear();
                r.registered_at_ms = wall_now_ms();
            }
        } else if (code == 401 || code == 407 || code == 423) {
            // 摘要鉴权/过期重试由 pjsua 内部自动完成，保持「注册中」
            r.code = code;
            if (r.state == RegState::Disabled) r.state = RegState::Registering;
        } else {
            r.state = RegState::Failed;
            r.code = code;
            if (code == 0) {
                r.last_error = prm.reason.empty() ? std::string("timeout") : prm.reason;
            } else {
                r.last_error = std::to_string(code) + " " + prm.reason;
            }
        }
        ++entry.generation;
        sip_log("reg %s code=%d exp=%u state=%s", account_id.c_str(), code, prm.expiration,
                to_string(r.state).c_str());
    }
    reg_cv.notify_all();
}

void PjsipEngine::Impl::handle_incoming_call(PjsipAccount* pa, pj::OnIncomingCallParam& prm) {
    PjsipCall* call = new PjsipCall(*pa, prm.callId);
    call->impl = this;
    call->account_id = pa->account_id;
    call->incoming = true;
    call->internal_id = new_call_id();

    // 单活动通话（Q13）：已有通话时回 486 Busy Here
    if (active_primary.fetch_add(1) != 0) {
        active_primary.fetch_sub(1);
        try {
            pj::CallOpParam op;
            op.statusCode = PJSIP_SC_BUSY_HERE;
            call->answer(op);
        } catch (pj::Error& e) {
            sip_log("reject busy failed: %s", e.info().c_str());
        }
        retire_call(call);
        return;
    }

    CallInfo info;
    info.call_id = call->internal_id;
    info.account_id = pa->account_id;
    info.direction = "in";
    info.state = CallState::Incoming;
    info.created_at_ms = wall_now_ms();
    try {
        pj::CallInfo ci = call->getInfo();
        info.sip_call_id = ci.callIdString;
        info.peer_number = uri_user(ci.remoteUri);
        info.to_number = uri_user(ci.localUri);
        call->dialed_number = info.peer_number;
        call->local_user = info.to_number;
    } catch (pj::Error& e) {
        sip_log("incoming getInfo failed: %s", e.info().c_str());
    }
    // 180 Ringing
    try {
        pj::CallOpParam op;
        op.statusCode = PJSIP_SC_RINGING;
        call->answer(op);
    } catch (pj::Error& e) {
        sip_log("ringing failed: %s", e.info().c_str());
    }

    Event ev;
    ev.kind = Event::Kind::Incoming;
    ev.call_id = call->internal_id;
    ev.account_id = pa->account_id;
    ev.info = info;
    ev.new_call = call;
    post(std::move(ev));
    sip_log("incoming call id=%s from=%s", call->internal_id.c_str(), info.peer_number.c_str());
}

void PjsipEngine::Impl::handle_call_state(PjsipCall* call, pj::OnCallStateParam&) {
    try {
        pj::CallInfo ci = call->getInfo();
        Event ev;
        if (call->consult) {
            ev.kind = Event::Kind::Consult;
            ev.call_id = call->primary_id;
            ev.sip_code = static_cast<int>(ci.lastStatusCode);
            switch (ci.state) {
                case PJSIP_INV_STATE_NULL:
                    ev.consult_state = CallState::Idle;
                    break;
                case PJSIP_INV_STATE_CALLING:
                    ev.consult_state = CallState::Dialing;
                    break;
                case PJSIP_INV_STATE_INCOMING:
                    ev.consult_state = CallState::Ringing;
                    break;
                case PJSIP_INV_STATE_EARLY:
                    ev.consult_state = CallState::Ringing;
                    break;
                case PJSIP_INV_STATE_CONNECTING:
                    ev.consult_state = CallState::Ringing;
                    break;
                case PJSIP_INV_STATE_CONFIRMED:
                    ev.consult_state = CallState::Connected;
                    break;
                case PJSIP_INV_STATE_DISCONNECTED:
                    ev.consult_state = CallState::Ended;
                    break;
            }
            post(std::move(ev));
            return;
        }

        CallInfo snap;
        snap.call_id = call->internal_id;
        snap.account_id = call->account_id;
        snap.direction = call->incoming ? "in" : "out";
        snap.sip_call_id = ci.callIdString;
        snap.peer_number = call->incoming ? uri_user(ci.remoteUri) : call->dialed_number;
        snap.to_number = call->incoming ? (call->local_user.empty() ? uri_user(ci.localUri)
                                                                   : call->local_user)
                                        : call->dialed_number;
        snap.sip_final_status =
            ci.state == PJSIP_INV_STATE_DISCONNECTED ? static_cast<int>(ci.lastStatusCode) : 0;
        switch (ci.state) {
            case PJSIP_INV_STATE_NULL:
                snap.state = CallState::Idle;
                break;
            case PJSIP_INV_STATE_CALLING:
                snap.state = CallState::Dialing;
                break;
            case PJSIP_INV_STATE_INCOMING:
                snap.state = CallState::Incoming;
                break;
            case PJSIP_INV_STATE_EARLY:
                snap.state = call->incoming ? CallState::Incoming : CallState::Ringing;
                break;
            case PJSIP_INV_STATE_CONNECTING:
                snap.state = call->incoming ? CallState::Connected : CallState::Ringing;
                break;
            case PJSIP_INV_STATE_CONFIRMED:
                snap.state = CallState::Connected;
                snap.sip_final_status = 200;
                break;
            case PJSIP_INV_STATE_DISCONNECTED:
                snap.state = CallState::Ended;
                break;
        }
        ev = Event{};
        ev.kind = Event::Kind::CallState;
        ev.call_id = call->internal_id;
        ev.account_id = call->account_id;
        ev.info = snap;
        post(std::move(ev));
    } catch (pj::Error& e) {
        sip_log("onCallState getInfo failed: %s", e.info().c_str());
    }
}

void PjsipEngine::Impl::handle_media_state(PjsipCall* call) { wire_call_audio(call); }

void PjsipEngine::Impl::wire_call_audio(PjsipCall* call) {
    if (!call) return;
    if (call->consult) {
        // 咨询转腿（PRD 6.4）：仅接通本地麦 ↔ 通话与通话 ↔ 扬声器；不参与录音 tap 与 AI 注入。
        // 无声卡模式（服务器/CI）下无物理声卡，直接跳过接线，避免触碰 null 设备。
        if (!audio_enabled) return;
        try {
            pj::AudioMedia aud_med = call->getAudioMedia(-1);
            pj::AudDevManager& mgr = ep->audDevManager();
            pj::AudioMedia& cap = mgr.getCaptureDevMedia();
            pj::AudioMedia& play = mgr.getPlaybackDevMedia();
            try { cap.stopTransmit(aud_med); } catch (pj::Error&) {}
            try { aud_med.stopTransmit(play); } catch (pj::Error&) {}
            cap.startTransmit(aud_med);
            aud_med.startTransmit(play);
            sip_log("consult audio wired call=%s", call->internal_id.c_str());
        } catch (pj::Error& e) {
            sip_log("consult media wiring failed: %s", e.info().c_str());
        }
        return;
    }
    try {
        pj::AudioMedia aud_med = call->getAudioMedia(-1);
        pj::AudDevManager& mgr = ep->audDevManager();
        // 无声卡模式下 getCaptureDevMedia/getPlaybackDevMedia 返回 null 设备引用，不抛异常；
        // 后续对物理声卡的 startTransmit/stopTransmit 会跳过，但纯软件 tap/注入端口照常工作。
        pj::AudioMedia& cap = mgr.getCaptureDevMedia();
        pj::AudioMedia& play = mgr.getPlaybackDevMedia();
        if (!call->audio.load()) {
            auto* ca = new CallAudio();
            ca->aud_med = aud_med;
            ca->cap_dev = cap;
            ca->play_dev = play;
            pj::MediaFormatAudio fmt = make_audio_port_format();
            ca->cap_port = new TapSinkPort();
            ca->cap_port->createPort("cd-cap", fmt);
            ca->rem_port = new TapSinkPort();
            ca->rem_port->createPort("cd-rem", fmt);
            ca->inj_port = new InjectSourcePort();
            ca->inj_port->createPort("cd-inj", fmt);
            call->audio.store(ca);
        }
        CallAudio* a = call->audio.load();
        // 幂等：re-INVITE（恢复/咨询转）会再次触发 onCallMediaState，先断开旧连接避免重复混音
        try { a->cap_dev.stopTransmit(a->aud_med); } catch (pj::Error&) {}
        try { a->cap_dev.stopTransmit(*a->cap_port); } catch (pj::Error&) {}
        try { a->aud_med.stopTransmit(*a->rem_port); } catch (pj::Error&) {}
        try { a->aud_med.stopTransmit(a->play_dev); } catch (pj::Error&) {}
        try { a->inj_port->stopTransmit(a->aud_med); } catch (pj::Error&) {}
        try { a->inj_port->stopTransmit(a->play_dev); } catch (pj::Error&) {}
        a->aud_med = aud_med;
        // 远端客户 tap → 录音右声道 / AI 上行（纯软件端口，无声卡模式也建立）
        a->aud_med.startTransmit(*a->rem_port);
        // AI 注入链路：AI TTS → 通话媒体（无声卡模式核心路径，AI 播报送给客户）
        a->inj_port->startTransmit(a->aud_med);
        if (audio_enabled) {
            // 有物理声卡才接麦克风/扬声器链路（坐席可听可说）
            // tap 链路：麦克风 → 左声道收集
            a->cap_dev.startTransmit(*a->cap_port);
            // 听筒链路：远端客户 → 扬声器
            a->aud_med.startTransmit(a->play_dev);
            // AI 注入同时送扬声器便于坐席监听（队列空时为空帧/静音）
            a->inj_port->startTransmit(a->play_dev);
            // 上行链路：本地麦 → 通话媒体（用户静音或 AI 接管抑制时断开）
            if (!call->muted.load() && !call->suppressed.load()) a->cap_dev.startTransmit(a->aud_med);
        }
        a->wired = true;
        sip_log("audio wired call=%s (no_snd=%d)", call->internal_id.c_str(), audio_enabled ? 0 : 1);
    } catch (pj::Error& e) {
        sip_log("media wiring failed: %s", e.info().c_str());
    }
}

void PjsipEngine::Impl::release_call_audio(PjsipCall* call) {
    if (!call) return;
    CallAudio* a = call->audio.exchange(nullptr);
    if (!a) return;
    auto safe_stop = [](const pj::AudioMedia* src, const pj::AudioMedia* sink) {
        if (!src || !sink) return;
        try {
            src->stopTransmit(*sink);
        } catch (...) {
        }
    };
    safe_stop(&a->cap_dev, &a->aud_med);
    safe_stop(&a->cap_dev, a->cap_port);
    safe_stop(&a->aud_med, a->rem_port);
    safe_stop(&a->aud_med, &a->play_dev);
    safe_stop(a->inj_port, &a->aud_med);
    safe_stop(a->inj_port, &a->play_dev);
    delete a->cap_port;  // ~AudioMediaPort 会从会议桥注销端口
    delete a->rem_port;
    delete a->inj_port;
    delete a;
}

void PjsipEngine::Impl::update_uplink(PjsipCall* call) {
    if (!call) return;
    if (!audio_enabled) return;  // 无声卡模式无麦克风，上行链路不接线
    CallAudio* a = call->audio.load();
    if (!a || !a->wired) return;
    const bool allow = !call->muted.load() && !call->suppressed.load();
    try {
        if (allow) {
            a->cap_dev.startTransmit(a->aud_med);
        } else {
            a->cap_dev.stopTransmit(a->aud_med);
        }
    } catch (pj::Error& e) {
        sip_log("update uplink failed: %s", e.info().c_str());
    }
}

void PjsipEngine::Impl::drain_audio() {
    for (auto& kv : calls) {
        CallEntry& entry = kv.second;
        PjsipCall* c = entry.call;
        if (!c) continue;
        CallAudio* a = c->audio.load();
        if (!a) continue;
        std::vector<int16_t> cap, rem;
        if (a->cap_port) a->cap_port->take(cap);
        if (a->rem_port) a->rem_port->take(rem);
        if (!audio_listener) continue;
        if (!cap.empty()) {
            audio_listener->on_sip_capture_audio(entry.info.call_id, cap.data(), cap.size());
        }
        if (!rem.empty()) {
            audio_listener->on_sip_remote_audio(entry.info.call_id, rem.data(), rem.size());
        }
    }
}

void PjsipEngine::Impl::release_audio_test() {
    DeviceTest& t = audio_test;
    if (t.wired) {
        try {
            if (t.tone) t.tone->stopTransmit(t.play_dev);
        } catch (...) {
        }
        try {
            if (t.tap) t.cap_dev.stopTransmit(*t.tap);
        } catch (...) {
        }
        t.wired = false;
    }
    delete t.tone;  // ~AudioMediaPort 从会议桥注销端口
    delete t.tap;
    t.tone = nullptr;
    t.tap = nullptr;
    t.active = false;
}

void PjsipEngine::Impl::poll_audio_test() {
    DeviceTest& t = audio_test;
    if (!t.active || now_ms < t.end_ms) return;
    std::vector<int16_t> cap;
    if (t.tap) t.tap->take(cap);
    release_audio_test();
    int level = -1;
    if (!cap.empty()) {
        double sum = 0.0;
        for (int16_t s : cap) sum += static_cast<double>(s) * static_cast<double>(s);
        const double rms = std::sqrt(sum / static_cast<double>(cap.size()));
        // 满幅 1 kHz 正弦 RMS≈23170 → 1000‰；超过按 1000 封顶
        level = static_cast<int>(std::min(1000.0, rms / 23170.0 * 1000.0));
    }
    t.result.state = AudioTestState::Done;
    t.result.input_level_permille = level;
    t.result.output_played = true;
    t.result.error.clear();
}

void PjsipEngine::Impl::handle_transfer_status(PjsipCall* call,
                                               const pj::OnCallTransferStatusParam& prm) {
    Event ev;
    ev.kind = Event::Kind::Transfer;
    ev.call_id = call->internal_id;
    ev.sip_code = static_cast<int>(prm.statusCode);
    {
        std::lock_guard<std::mutex> lk(call->mtx);
        ev.target = call->transfer_target;
    }
    const int code = ev.sip_code;
    if (prm.finalNotify) {
        ev.outcome = (code >= 200 && code < 300) ? TransferOutcome::Succeeded
                                                 : TransferOutcome::Failed;
    } else if (code >= 100 && code < 200) {
        // 1xx 临时响应（100 Trying / 202 Accepted 等）→ 转接进行中
        ev.outcome = TransferOutcome::InProgress;
    } else if (code >= 200 && code < 300) {
        // 2xx 表示 REFER 已被接受（部分 PBX 直接回 200 而非 NOTIFY）
        ev.outcome = TransferOutcome::InProgress;
    } else {
        // 4xx / 5xx / 6xx：PBX 拒绝/失败（如 403 Forbidden、404 Not Found、486 Busy）
        ev.outcome = TransferOutcome::Failed;
    }
    post(std::move(ev));
}

// ---------------- Impl：主线程事件处理 ----------------

void PjsipEngine::Impl::process_events() {
    for (;;) {
        Event ev;
        {
            std::lock_guard<std::mutex> lk(ev_mtx);
            if (events.empty()) break;
            ev = std::move(events.front());
            events.pop_front();
        }
        handle_event(ev);
    }
}

void PjsipEngine::Impl::handle_event(Event& ev) {
    switch (ev.kind) {
        case Event::Kind::Incoming: {
            if (!ev.new_call) break;
            if (calls.count(ev.call_id)) {
                retire_call(ev.new_call);
                break;
            }
            CallEntry entry;
            entry.id = ev.call_id;
            entry.call = ev.new_call;
            entry.info = ev.info;
            entry.account_id = ev.account_id;
            auto ins = calls.emplace(ev.call_id, entry);
            if (listener) listener->on_incoming_call(ins.first->second.info);
            break;
        }
        case Event::Kind::CallState: {
            CallEntry* entry = find_call(ev.call_id);
            if (!entry || !entry->call) break;
            CallInfo& cur = entry->info;
            if (cur.state == CallState::Ended) break;  // 已结束，忽略重复事件
            const CallState prev = cur.state;
            if (!ev.info.sip_call_id.empty()) cur.sip_call_id = ev.info.sip_call_id;
            if (cur.peer_number.empty()) cur.peer_number = ev.info.peer_number;
            if (cur.to_number.empty()) cur.to_number = ev.info.to_number;
            if (!ev.info.account_id.empty()) cur.account_id = ev.info.account_id;
            if (ev.info.sip_final_status > 0) cur.sip_final_status = ev.info.sip_final_status;

            CallState next = ev.info.state;
            if (next == CallState::Connected && entry->held) next = CallState::Held;
            if (next == CallState::Ended) {
                cur.state = CallState::Ended;
                cur.ended_at_ms = now_ms > 0 ? now_ms : wall_now_ms();
                if (cur.end_reason.empty()) {
                    // 未接/拒接的呼出或来电由 CallManager 按 sip_final_status/outcome 归类
                    if (prev == CallState::Incoming) cur.end_reason.clear();
                }
                if (!entry->ended_decremented) {
                    entry->ended_decremented = true;
                    if (active_primary.load() > 0) active_primary.fetch_sub(1);
                }
                // 主通话结束：清理咨询腿
                auto cit = consults.find(ev.call_id);
                if (cit != consults.end()) {
                    if (cit->second.call) {
                        try {
                            pj::CallOpParam op;
                            op.statusCode = PJSIP_SC_OK;
                            cit->second.call->hangup(op);
                        } catch (pj::Error&) {
                        }
                        retire_call(cit->second.call);
                        cit->second.call = nullptr;
                    }
                    consults.erase(cit);
                    if (listener) listener->on_consult_state_changed(ev.call_id, CallState::Idle, 0);
                }
                release_call_audio(entry->call);
                emit_call_state(*entry);
                break;
            }
            if (next == CallState::Connected) {
                if (cur.connected_at_ms == 0) cur.connected_at_ms = now_ms > 0 ? now_ms : wall_now_ms();
            }
            cur.state = next;
            if (prev != cur.state || ev.info.sip_final_status > 0) emit_call_state(*entry);
            break;
        }
        case Event::Kind::Consult: {
            auto cit = consults.find(ev.call_id);
            if (cit == consults.end()) break;
            ConsultEntry& ce = cit->second;
            if (ev.consult_state == CallState::Ended) {
                const int code = ev.sip_code;
                if (ce.call) {
                    retire_call(ce.call);
                    ce.call = nullptr;
                }
                const std::string primary_id = ce.primary_id;
                if (ce.call) release_call_audio(ce.call);
                consults.erase(cit);
                // 咨询失败/被拒/对方挂断：恢复主通话并通知 UI 回到输入状态
                CallEntry* primary = find_call(primary_id);
                if (primary) unhold_primary(*primary);
                if (listener) listener->on_consult_state_changed(primary_id, CallState::Idle, code);
                break;
            }
            ce.state = ev.consult_state;
            ce.sip_code = ev.sip_code;
            if (listener) listener->on_consult_state_changed(ev.call_id, ev.consult_state, ev.sip_code);
            break;
        }
        case Event::Kind::Transfer: {
            CallEntry* entry = find_call(ev.call_id);
            if (!entry || !entry->call) break;
            if (ev.outcome == TransferOutcome::InProgress) {
                if (listener) listener->on_transfer_progress(ev.call_id, TransferOutcome::InProgress, ev.sip_code, ev.target);
            } else if (ev.outcome == TransferOutcome::Succeeded) {
                entry->info.end_reason = "transferred";
                if (listener)
                    listener->on_transfer_progress(ev.call_id, TransferOutcome::Succeeded, ev.sip_code, ev.target);
                try {
                    pj::CallOpParam op;
                    op.statusCode = PJSIP_SC_OK;
                    entry->call->hangup(op);
                } catch (pj::Error&) {
                }
            } else {
                // 转接失败：恢复通话状态
                if (entry->info.state == CallState::Transferring) {
                    entry->info.state = entry->held ? CallState::Held : CallState::Connected;
                    entry->info.transfer_target.clear();
                    emit_call_state(*entry);
                }
                if (listener) listener->on_transfer_progress(ev.call_id, TransferOutcome::Failed, ev.sip_code, ev.target);
            }
            break;
        }
    }
}

void PjsipEngine::Impl::notify_reg_changes() {
    std::vector<std::shared_ptr<AccountEntry>> list;
    {
        std::lock_guard<std::mutex> lk(reg_mtx);
        list.reserve(accounts.size());
        for (auto& kv : accounts) list.push_back(kv.second);
    }
    for (auto& entry : list) {
        RegRuntime reg;
        {
            std::lock_guard<std::mutex> lk(reg_mtx);
            if (accounts.find(entry->id) == accounts.end()) continue;
            reg = entry->reg;
        }
        const bool changed = !entry->has_notified || entry->notified.state != reg.state ||
                             entry->notified.code != reg.code ||
                             entry->notified.last_error != reg.last_error ||
                             entry->notified.reason != reg.reason ||
                             entry->notified.expires != reg.expires;
        if (!changed) continue;
        entry->notified = reg;
        entry->has_notified = true;
        if (listener) listener->on_registration_changed(entry->id, reg);
    }
}

void PjsipEngine::Impl::cleanup_calls() {
    for (auto& kv : calls) {
        CallEntry& entry = kv.second;
        if (entry.info.state == CallState::Ended && entry.call && !entry.retired) {
            entry.retired = true;
            retire_call(entry.call);
            entry.call = nullptr;
        }
    }
}

// ---------------- PjsipEngine：ISipEngine ----------------

PjsipEngine::PjsipEngine() : impl_(new Impl()) { impl_->ready = impl_->init(); }

PjsipEngine::~PjsipEngine() {
    if (impl_) impl_->shutdown();
}

bool PjsipEngine::ready() const { return impl_ && impl_->ready; }

void PjsipEngine::set_listener(SipEventListener* listener) {
    if (impl_) impl_->listener = listener;
}

bool PjsipEngine::upsert_account(const Account& acc, const std::string& password) {
    if (!impl_ || !impl_->ready) return false;

    auto build_cfg = [&](pj::AccountConfig& acfg) -> bool {
        pj::AccountConfig c;
        const SignalTarget srv = resolve_server_target(acc);
        std::string domain = rules::trim(acc.domain);
        if (domain.empty()) domain = srv.host;
        if (domain.empty()) domain = "localhost";
        const std::string user = rules::trim(acc.username);
        c.idUri = "sip:" + user + "@" + domain;
        if (!srv.error.empty()) {
            return false;
        }
        c.regConfig.registrarUri =
            "sip:" + srv.host + ":" + std::to_string(srv.port);
        c.regConfig.registerOnAdd = false;
        c.regConfig.timeoutSec = static_cast<unsigned>(acc.reg_expires > 0 ? acc.reg_expires : 300);
        c.regConfig.firstRetryIntervalSec = 5;
        c.regConfig.retryIntervalSec = 30;
        c.regConfig.unregWaitMsec = 2000;
        c.sipConfig.authCreds.push_back(
            pj::AuthCredInfo("digest", "*", user, 0, password));
        const auto tit = impl_->transport_ids.find(static_cast<int>(acc.transport));
        if (tit != impl_->transport_ids.end()) c.sipConfig.transportId = tit->second;
        if (acc.ob_on) {
            const SignalTarget proxy = resolve_outbound_target(acc);
            if (proxy.error.empty()) {
                c.sipConfig.proxies.push_back("sip:" + proxy.host + ":" +
                                              std::to_string(proxy.port));
            }
            if (acc.ob_auth == ProxyAuth::Separate && !acc.ob_username.empty()) {
                c.sipConfig.authCreds.push_back(pj::AuthCredInfo("digest", "*", acc.ob_username, 0, ""));
            }
        }
        // SRTP 可选/强制时不强制要求 TLS 信令（UDP 下 PBX 通常明文信令 + 可选 SRTP）
        c.mediaConfig.srtpSecureSignaling = 0;
        switch (acc.srtp) {
            case SrtpMode::Optional:
                c.mediaConfig.srtpUse = PJMEDIA_SRTP_OPTIONAL;
                break;
            case SrtpMode::Off:
                c.mediaConfig.srtpUse = PJMEDIA_SRTP_DISABLED;
                break;
            case SrtpMode::Mandatory:
                c.mediaConfig.srtpUse = PJMEDIA_SRTP_MANDATORY;
                break;
        }
        acfg = c;
        return true;
    };

    pj::AccountConfig acfg;
    const bool cfg_ok = build_cfg(acfg);

    std::shared_ptr<AccountEntry> existing = impl_->find_account(acc.id);
    pj::AccountConfig final_cfg;
    // build_cfg 内直接赋值 acfg；这里再取一次（避免 lambda 内 return false 时 acfg 未写入）
    if (cfg_ok) {
        final_cfg = acfg;
    } else {
        // 服务器地址解析失败：仍创建账号（不发 REGISTER），注册状态置 Failed
        pj::AccountConfig c;
        std::string domain = rules::trim(acc.domain);
        if (domain.empty()) domain = "localhost";
        c.idUri = "sip:" + rules::trim(acc.username) + "@" + domain;
        c.regConfig.registerOnAdd = false;
        c.regConfig.timeoutSec = static_cast<unsigned>(acc.reg_expires > 0 ? acc.reg_expires : 300);
        c.sipConfig.authCreds.push_back(
            pj::AuthCredInfo("digest", "*", rules::trim(acc.username), 0, password));
        const auto tit = impl_->transport_ids.find(static_cast<int>(acc.transport));
        if (tit != impl_->transport_ids.end()) c.sipConfig.transportId = tit->second;
        final_cfg = c;
    }

    if (existing && existing->acc) {
        try {
            existing->acc->modify(final_cfg);
            {
                std::lock_guard<std::mutex> lk(impl_->reg_mtx);
                existing->cfg = acc;
                existing->reg = RegRuntime{};
                existing->reg.expires = acc.reg_expires;
                existing->reg.state = acc.enabled ? RegState::Registering : RegState::Disabled;
                if (!cfg_ok) {
                    existing->reg.state = RegState::Failed;
                    existing->reg.last_error = "SIP_SERVER_INVALID";
                }
                existing->has_notified = false;
                ++existing->generation;
            }
            impl_->reg_cv.notify_all();
            if (acc.enabled && cfg_ok) {
                try {
                    existing->acc->setRegistration(true);
                } catch (pj::Error& e) {
                    std::lock_guard<std::mutex> lk(impl_->reg_mtx);
                    existing->reg.state = RegState::Failed;
                    existing->reg.last_error = e.info();
                    existing->has_notified = false;
                    ++existing->generation;
                }
            } else if (!acc.enabled) {
                try {
                    existing->acc->setRegistration(false);
                } catch (pj::Error&) {
                }
            }
            return true;
        } catch (pj::Error& e) {
            sip_log("account modify failed (%s), recreating", e.info().c_str());
            {
                std::lock_guard<std::mutex> lk(impl_->reg_mtx);
                auto it = impl_->accounts.find(acc.id);
                if (it != impl_->accounts.end()) {
                    if (it->second->acc) {
                        std::lock_guard<std::mutex> rlk(impl_->retired_mtx);
                        impl_->retired_accounts.push_back(it->second->acc);
                        it->second->acc = nullptr;
                    }
                    impl_->accounts.erase(it);
                }
            }
            existing.reset();
        }
    }

    auto entry = std::make_shared<AccountEntry>();
    entry->id = acc.id;
    entry->cfg = acc;
    entry->reg.expires = acc.reg_expires;
    entry->reg.state = acc.enabled ? RegState::Registering : RegState::Disabled;

    auto* pa = new PjsipAccount();
    pa->impl = impl_.get();
    pa->account_id = acc.id;
    try {
        pa->create(final_cfg, false);
        entry->acc = pa;
    } catch (pj::Error& e) {
        delete pa;
        entry->acc = nullptr;
        entry->reg.state = RegState::Failed;
        entry->reg.last_error = e.info();
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        impl_->accounts[acc.id] = entry;
        return false;
    }
    if (!cfg_ok) {
        entry->reg.state = RegState::Failed;
        entry->reg.last_error = "SIP_SERVER_INVALID";
    }
    {
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        impl_->accounts[acc.id] = entry;
        ++entry->generation;
    }
    impl_->reg_cv.notify_all();
    if (acc.enabled && cfg_ok) {
        try {
            pa->setRegistration(true);
        } catch (pj::Error& e) {
            std::lock_guard<std::mutex> lk(impl_->reg_mtx);
            entry->reg.state = RegState::Failed;
            entry->reg.last_error = e.info();
            ++entry->generation;
        }
    }
    sip_log("account %s upserted (enabled=%d cfg_ok=%d)", acc.id.c_str(), acc.enabled ? 1 : 0,
            cfg_ok ? 1 : 0);
    return true;
}

bool PjsipEngine::remove_account(const std::string& account_id) {
    if (!impl_ || !impl_->ready) return false;
    std::shared_ptr<AccountEntry> entry;
    {
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        auto it = impl_->accounts.find(account_id);
        if (it == impl_->accounts.end()) return false;
        entry = it->second;
        impl_->accounts.erase(it);
    }
    if (entry->acc) {
        try {
            entry->acc->setRegistration(false);
        } catch (...) {
        }
        std::lock_guard<std::mutex> lk(impl_->retired_mtx);
        impl_->retired_accounts.push_back(entry->acc);
        entry->acc = nullptr;
    }
    // 账号下正在进行的通话全部结束
    for (auto& kv : impl_->calls) {
        CallEntry& ce = kv.second;
        if (ce.account_id == account_id && ce.call && ce.info.state != CallState::Ended &&
            ce.info.state != CallState::Idle) {
            try {
                pj::CallOpParam op;
                op.statusCode = PJSIP_SC_OK;
                ce.call->hangup(op);
            } catch (pj::Error&) {
            }
        }
    }
    if (impl_->listener) {
        RegRuntime disabled;
        disabled.state = RegState::Disabled;
        impl_->listener->on_registration_changed(account_id, disabled);
    }
    return true;
}

void PjsipEngine::set_account_enabled(const std::string& account_id, bool enabled) {
    if (!impl_ || !impl_->ready) return;
    std::shared_ptr<AccountEntry> entry = impl_->find_account(account_id);
    if (!entry || !entry->acc) return;
    {
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        entry->cfg.enabled = enabled;
        entry->reg = RegRuntime{};
        entry->reg.expires = entry->cfg.reg_expires;
        entry->reg.state = enabled ? RegState::Registering : RegState::Disabled;
        entry->has_notified = false;
        ++entry->generation;
    }
    impl_->reg_cv.notify_all();
    try {
        entry->acc->setRegistration(enabled);
    } catch (pj::Error& e) {
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        entry->reg.state = RegState::Failed;
        entry->reg.last_error = e.info();
        entry->has_notified = false;
        ++entry->generation;
    }
}

TestResult PjsipEngine::test_connection(const std::string& account_id) {
    TestResult out;
    if (!impl_ || !impl_->ready) {
        out.error_code = "SIP_ENGINE_NOT_READY";
        out.message = "连接测试失败：SIP 引擎未初始化";
        return out;
    }
    std::shared_ptr<AccountEntry> entry = impl_->find_account(account_id);
    if (!entry) {
        out.error_code = "SIP_ACCOUNT_NOT_FOUND";
        out.message = "连接测试失败：线路不存在";
        return out;
    }
    if (!entry->cfg.enabled || !entry->acc) {
        out.ok = false;
        out.sip_code = 0;
        out.error_code = "SIP_ACCOUNT_DISABLED";
        out.message = "连接测试失败：线路未启用";
        return out;
    }
    int gen = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->reg_mtx);
        entry->reg = RegRuntime{};
        entry->reg.expires = entry->cfg.reg_expires;
        entry->reg.state = RegState::Registering;
        entry->has_notified = false;
        gen = ++entry->generation;
    }
    impl_->reg_cv.notify_all();
    const auto t0 = std::chrono::steady_clock::now();
    try {
        entry->acc->setRegistration(true);
    } catch (pj::Error& e) {
        out.ok = false;
        out.error_code = "SIP_REG_FAILED";
        out.message = "连接测试失败：" + e.info();
        return out;
    }
    RegRuntime reg;
    {
        std::unique_lock<std::mutex> lk(impl_->reg_mtx);
        impl_->reg_cv.wait_for(lk, std::chrono::seconds(8), [&]() {
            return entry->generation != gen && entry->reg.state != RegState::Registering;
        });
        reg = entry->reg;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    out.rtt_ms = static_cast<int>(ms);
    out.sip_code = reg.code;
    if (reg.state == RegState::Registered) {
        out.ok = true;
        out.message = "连接测试通过：REGISTER " + std::to_string(reg.code) + " OK · 往返 " +
                      std::to_string(out.rtt_ms) + "ms";
    } else if (reg.state == RegState::Registering) {
        out.ok = false;
        out.error_code = "timeout";
        out.message = "连接测试失败：注册超时（8 秒）";
    } else {
        out.ok = false;
        out.error_code = "SIP_REG_FAILED";
        if (reg.code > 0) {
            out.message = "连接测试失败：SIP " + std::to_string(reg.code) +
                          (reg.reason.empty() ? "" : " · " + reg.reason) + " · 往返 " +
                          std::to_string(out.rtt_ms) + "ms";
        } else {
            out.message = "连接测试失败：网络不可达" +
                          (reg.last_error.empty() ? "" : "（" + reg.last_error + "）");
        }
    }
    return out;
}

bool PjsipEngine::is_registered(const std::string& account_id) const {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lk(impl_->reg_mtx);
    auto it = impl_->accounts.find(account_id);
    return it != impl_->accounts.end() && it->second->reg.state == RegState::Registered;
}

bool PjsipEngine::has_registered_account() const {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lk(impl_->reg_mtx);
    for (const auto& kv : impl_->accounts) {
        if (kv.second->reg.state == RegState::Registered) return true;
    }
    return false;
}

RegRuntime PjsipEngine::registration(const std::string& account_id) const {
    if (!impl_) return RegRuntime{};
    std::lock_guard<std::mutex> lk(impl_->reg_mtx);
    auto it = impl_->accounts.find(account_id);
    return it == impl_->accounts.end() ? RegRuntime{} : it->second->reg;
}

const Account* PjsipEngine::account(const std::string& account_id) const {
    if (!impl_) return nullptr;
    std::lock_guard<std::mutex> lk(impl_->reg_mtx);
    auto it = impl_->accounts.find(account_id);
    return it == impl_->accounts.end() ? nullptr : &it->second->cfg;
}

std::string PjsipEngine::dial(const std::string& account_id, const std::string& raw_number,
                              std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return std::string();
    };
    if (!impl_ || !impl_->ready) return fail("SIP 引擎未初始化");
    std::shared_ptr<AccountEntry> entry = impl_->find_account(account_id);
    if (!entry) return fail("请选择外呼线路");
    if (!entry->cfg.enabled) return fail("线路未启用，无法呼叫");
    if (!entry->acc) return fail("线路未初始化");
    if (!is_registered(account_id)) return fail("线路未注册，无法呼叫");
    if (!is_valid_dial_number(raw_number)) return fail("请输入号码");
    if (impl_->active_primary.fetch_add(1) != 0) {
        impl_->active_primary.fetch_sub(1);
        return fail("当前有通话进行中");
    }

    const std::string target = build_outbound_target(entry->cfg, raw_number);
    const std::string uri = build_target_uri(entry->cfg, target);
    auto* call = new PjsipCall(*entry->acc);
    call->impl = impl_.get();
    call->account_id = account_id;
    call->incoming = false;
    call->dialed_number = target;
    call->local_user = rules::trim(entry->cfg.username);
    call->internal_id = impl_->new_call_id();

    try {
        pj::CallOpParam op(true);
        call->makeCall(uri, op);
    } catch (pj::Error& e) {
        impl_->active_primary.fetch_sub(1);
        delete call;
        return fail("呼叫失败：" + e.info());
    }

    CallEntry ce;
    ce.id = call->internal_id;
    ce.call = call;
    ce.account_id = account_id;
    ce.info.call_id = call->internal_id;
    ce.info.account_id = account_id;
    ce.info.direction = "out";
    ce.info.peer_number = target;
    ce.info.to_number = target;
    ce.info.state = CallState::Dialing;
    ce.info.created_at_ms = impl_->now_ms > 0 ? impl_->now_ms : wall_now_ms();
    ce.info.sip_call_id = uuid_v4() + "@calldesk";
    try {
        pj::CallInfo ci = call->getInfo();
        if (!ci.callIdString.empty()) ce.info.sip_call_id = ci.callIdString;
    } catch (pj::Error&) {
    }
    const std::string id = ce.id;
    auto ins = impl_->calls.emplace(id, ce);
    impl_->emit_call_state(ins.first->second);
    sip_log("dial %s -> %s (%s)", id.c_str(), uri.c_str(), ce.info.sip_call_id.c_str());
    return id;
}

bool PjsipEngine::answer(const std::string& call_id) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (entry->info.state != CallState::Incoming) return false;
    try {
        pj::CallOpParam op;
        op.statusCode = PJSIP_SC_OK;
        entry->call->answer(op);
        return true;
    } catch (pj::Error& e) {
        sip_log("answer failed: %s", e.info().c_str());
        return false;
    }
}

bool PjsipEngine::reject(const std::string& call_id) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (entry->info.state != CallState::Incoming) return false;
    try {
        pj::CallOpParam op;
        op.statusCode = PJSIP_SC_DECLINE;
        entry->call->hangup(op);
        return true;
    } catch (pj::Error& e) {
        sip_log("reject failed: %s", e.info().c_str());
        return false;
    }
}

bool PjsipEngine::hangup(const std::string& call_id) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (entry->info.state == CallState::Ended || entry->info.state == CallState::Idle) return false;
    // 结束咨询腿
    auto cit = impl_->consults.find(call_id);
    if (cit != impl_->consults.end()) {
        if (cit->second.call) {
            try {
                pj::CallOpParam op;
                op.statusCode = PJSIP_SC_OK;
                cit->second.call->hangup(op);
            } catch (pj::Error&) {
            }
            impl_->retire_call(cit->second.call);
            cit->second.call = nullptr;
        }
        impl_->consults.erase(cit);
    }
    try {
        pj::CallOpParam op;
        op.statusCode = PJSIP_SC_OK;
        entry->call->hangup(op);
        return true;
    } catch (pj::Error& e) {
        sip_log("hangup failed: %s", e.info().c_str());
        return false;
    }
}

bool PjsipEngine::set_hold(const std::string& call_id, bool hold) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (hold) {
        if (entry->info.state != CallState::Connected || entry->held) return false;
    } else {
        if (!entry->held) return false;
    }
    try {
        if (hold) {
            pj::CallOpParam op(true);
            entry->call->setHold(op);
            entry->held = true;
            entry->info.state = CallState::Held;
        } else {
            pj::CallOpParam op(true);
            op.opt.flag = PJSUA_CALL_UNHOLD;
            entry->call->reinvite(op);
            entry->held = false;
            entry->info.state = CallState::Connected;
        }
    } catch (pj::Error& e) {
        sip_log("set_hold failed: %s", e.info().c_str());
        return false;
    }
    impl_->emit_call_state(*entry);
    return true;
}

bool PjsipEngine::set_mute(const std::string& call_id, bool mute) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    entry->call->muted.store(mute);
    entry->info.muted = mute;
    // 真实静音：仅断开「本地麦 → 通话媒体」的上行发送；录音 tap（cap_port）继续采集本地麦（Q11）
    impl_->update_uplink(entry->call);
    return true;
}

void PjsipEngine::set_audio_listener(SipAudioListener* listener) {
    if (impl_) impl_->audio_listener = listener;
}

bool PjsipEngine::push_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    if (!impl_ || !pcm || samples == 0) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    CallAudio* a = entry->call->audio.load();
    if (!a || !a->inj_port) return false;
    if (entry->info.state != CallState::Connected) return false;  // 保持/转接/未接通不向客户播报
    a->inj_port->push(pcm, samples);
    return true;
}

void PjsipEngine::flush_remote_audio(const std::string& call_id) {
    if (!impl_) return;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return;
    CallAudio* a = entry->call->audio.load();
    if (!a || !a->inj_port) return;
    a->inj_port->flush();
}

void PjsipEngine::set_uplink_suppressed(const std::string& call_id, bool suppressed) {
    if (!impl_) return;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return;
    entry->call->suppressed.store(suppressed);
    impl_->update_uplink(entry->call);
}

bool PjsipEngine::send_dtmf(const std::string& call_id, const std::string& digits) {
    if (!impl_ || !is_valid_dtmf_digits(digits)) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (entry->info.state != CallState::Connected) return false;  // 仅接通态发送，保持/转接中拒绝
    const std::string d = normalize_dtmf_digits(digits);
    try {
        // RFC 2833（telephone-event/8000）优先；对端未协商时回退 pjsua 默认方式（SIP INFO / 带内）
        pj::CallSendDtmfParam param;
        param.method = PJSUA_DTMF_METHOD_RFC2833;
        param.digits = d;
        try {
            entry->call->sendDtmf(param);
        } catch (pj::Error&) {
            entry->call->dialDtmf(d);
        }
        sip_log("dtmf sent call=%s digits=%s", call_id.c_str(), d.c_str());
        return true;
    } catch (pj::Error& e) {
        sip_log("send dtmf failed: %s", e.info().c_str());
        return false;
    }
}

std::vector<SipAudioDevice> PjsipEngine::audio_devices() const {
    std::vector<SipAudioDevice> out;
    out.push_back(SipAudioDevice{"default", "系统默认设备", true, true, true});
    if (!impl_ || !impl_->ready || !impl_->audio_enabled) return out;
    try {
        const pj::AudioDevInfoVector2 devs = impl_->ep->audDevManager().enumDev2();
        for (const auto& d : devs) {
            SipAudioDevice x;
            x.id = std::to_string(static_cast<int>(d.id));
            x.name = d.name.empty() ? ("音频设备 #" + x.id) : d.name;
            x.has_input = d.inputCount > 0;
            x.has_output = d.outputCount > 0;
            if (!x.has_input && !x.has_output) continue;
            out.push_back(x);
        }
    } catch (pj::Error& e) {
        sip_log("enum audio devices failed: %s", e.info().c_str());
    }
    return out;
}

bool PjsipEngine::apply_audio_devices(const std::string& input_id, const std::string& output_id,
                                      std::string* error) {
    if (!impl_ || !impl_->ready) {
        if (error) *error = "SIP 引擎未就绪";
        return false;
    }
    const std::string in = input_id.empty() ? "default" : input_id;
    const std::string out = output_id.empty() ? "default" : output_id;
    if (!impl_->audio_enabled) {
        // 无声卡联调模式：仅记录选择
        impl_->sel_input = in;
        impl_->sel_output = out;
        return true;
    }
    try {
        pj::AudDevManager& mgr = impl_->ep->audDevManager();
        const pj::AudioDevInfoVector2 devs = mgr.enumDev2();
        auto resolve = [&devs](const std::string& id, bool want_input, int def_dev, int* dev_out,
                               std::string* err) -> bool {
            if (id == "default") {
                *dev_out = def_dev;
                return true;
            }
            int idx = -1;
            try {
                size_t used = 0;
                idx = std::stoi(id, &used);
                if (used != id.size()) idx = -1;
            } catch (...) {
                idx = -1;
            }
            if (idx < 0) {
                if (err) *err = "音频设备编号无效";
                return false;
            }
            for (const auto& d : devs) {
                if (static_cast<int>(d.id) != idx) continue;
                if (want_input && d.inputCount == 0) {
                    if (err) *err = "所选设备不支持录音输入";
                    return false;
                }
                if (!want_input && d.outputCount == 0) {
                    if (err) *err = "所选设备不支持播放输出";
                    return false;
                }
                *dev_out = idx;
                return true;
            }
            if (err) *err = "音频设备不存在（可能已拔出）";
            return false;
        };
        int cap_dev = PJMEDIA_AUD_DEFAULT_CAPTURE_DEV;
        int play_dev = PJMEDIA_AUD_DEFAULT_PLAYBACK_DEV;
        if (!resolve(in, true, PJMEDIA_AUD_DEFAULT_CAPTURE_DEV, &cap_dev, error)) return false;
        if (!resolve(out, false, PJMEDIA_AUD_DEFAULT_PLAYBACK_DEV, &play_dev, error)) return false;
        // pjsua2 setCaptureDev/setPlaybackDev 使用 NO_IMMEDIATE_OPEN：仅更新选择，下次打开媒体时生效
        mgr.setCaptureDev(cap_dev);
        mgr.setPlaybackDev(play_dev);
        impl_->sel_input = in;
        impl_->sel_output = out;
        sip_log("audio devices selected capture=%d playback=%d", cap_dev, play_dev);
        return true;
    } catch (pj::Error& e) {
        if (error) *error = e.info();
        return false;
    }
}

bool PjsipEngine::start_audio_test(int duration_ms) {
    if (!impl_ || !impl_->ready) return false;
    Impl::DeviceTest& t = impl_->audio_test;
    if (t.active) return false;
    if (!impl_->audio_enabled) {
        t.result = SipAudioTestResult{AudioTestState::Failed, -1, false,
                                      "当前为无声卡模式（CALLDESK_SIP_NO_AUDIO），无法测试音频设备"};
        return false;
    }
    if (!impl_->calls.empty()) {
        t.result = SipAudioTestResult{AudioTestState::Failed, -1, false,
                                      "通话中无法进行设备自检，请在空闲时重试"};
        return false;
    }
    try {
        pj::AudDevManager& mgr = impl_->ep->audDevManager();
        pj::MediaFormatAudio fmt = make_audio_port_format();
        t.tone = new ToneSourcePort();
        t.tone->createPort("cd-test-tone", fmt);
        t.tap = new TapSinkPort();
        t.tap->createPort("cd-test-tap", fmt);
        t.play_dev = mgr.getPlaybackDevMedia();
        t.cap_dev = mgr.getCaptureDevMedia();
        t.tone->startTransmit(t.play_dev);  // 测试音 → 扬声器
        t.cap_dev.startTransmit(*t.tap);    // 麦克风 → 采集端口（回环电平）
        t.wired = true;
        t.active = true;
        if (duration_ms <= 0) duration_ms = 3000;
        t.end_ms = impl_->now_ms + duration_ms;
        t.result = SipAudioTestResult{AudioTestState::Running, -1, false, ""};
        sip_log("audio device test started duration=%d", duration_ms);
        return true;
    } catch (pj::Error& e) {
        impl_->release_audio_test();
        t.result = SipAudioTestResult{AudioTestState::Failed, -1, false,
                                      std::string("打开音频设备失败：") + e.info()};
        return false;
    }
}

SipAudioTestResult PjsipEngine::audio_test_result() const {
    if (!impl_) return {};
    if (impl_->audio_test.active) {
        SipAudioTestResult r;
        r.state = AudioTestState::Running;
        r.input_level_permille = -1;
        return r;
    }
    return impl_->audio_test.result;
}

bool PjsipEngine::blind_transfer(const std::string& call_id, const std::string& target) {
    if (!impl_) return false;
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return false;
    if (entry->info.state != CallState::Connected && entry->info.state != CallState::Held) return false;
    if (target.empty()) return false;
    std::shared_ptr<AccountEntry> acct = impl_->find_account(entry->account_id);
    if (!acct) return false;
    const std::string uri = build_target_uri(acct->cfg, target);
    {
        std::lock_guard<std::mutex> lk(entry->call->mtx);
        entry->call->transfer_target = target;
    }
    try {
        pj::CallOpParam op(true);
        entry->call->xfer(uri, op);
    } catch (pj::Error& e) {
        sip_log("xfer failed: %s", e.info().c_str());
        return false;
    }
    entry->info.state = CallState::Transferring;
    entry->info.transfer_target = target;
    impl_->emit_call_state(*entry);
    return true;
}

bool PjsipEngine::start_attended_transfer(const std::string& call_id, const std::string& target,
                                          std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!impl_) return fail("SIP 引擎未初始化");
    CallEntry* entry = impl_->find_call(call_id);
    if (!entry || !entry->call) return fail("当前没有可转接的通话");
    if (entry->info.state != CallState::Connected) return fail("当前通话状态无法发起咨询转");
    if (impl_->consults.count(call_id)) return fail("转接或咨询已在进行中");
    const std::string t = rules::trim(target);
    if (t.empty()) return fail("请输入转接目标");
    std::shared_ptr<AccountEntry> acct = impl_->find_account(entry->account_id);
    if (!acct || !acct->acc) return fail("线路未初始化");
    const std::string uri = build_target_uri(acct->cfg, t);
    auto* consult = new PjsipCall(*acct->acc);
    consult->impl = impl_.get();
    consult->account_id = entry->account_id;
    consult->consult = true;
    consult->primary_id = call_id;
    consult->internal_id = call_id + "#consult";
    consult->dialed_number = t;
    try {
        pj::CallOpParam op(true);
        consult->makeCall(uri, op);
    } catch (pj::Error& e) {
        delete consult;
        return fail("咨询呼叫失败：" + e.info());
    }
    // 保持主通话
    try {
        pj::CallOpParam hop(true);
        entry->call->setHold(hop);
    } catch (pj::Error& e) {
        try {
            pj::CallOpParam op;
            op.statusCode = PJSIP_SC_OK;
            consult->hangup(op);
        } catch (pj::Error&) {
        }
        impl_->retire_call(consult);
        return fail("保持主通话失败：" + e.info());
    }
    entry->held = true;
    entry->info.state = CallState::Held;
    impl_->emit_call_state(*entry);

    ConsultEntry ce;
    ce.primary_id = call_id;
    ce.target = t;
    ce.call = consult;
    ce.state = CallState::Dialing;
    ce.active = true;
    impl_->consults[call_id] = ce;
    if (impl_->listener) impl_->listener->on_consult_state_changed(call_id, CallState::Dialing, 0);
    return true;
}

bool PjsipEngine::complete_attended_transfer(const std::string& call_id) {
    if (!impl_) return false;
    auto cit = impl_->consults.find(call_id);
    CallEntry* entry = impl_->find_call(call_id);
    if (cit == impl_->consults.end() || !cit->second.active || !cit->second.call) return false;
    if (!entry || !entry->call) return false;
    if (cit->second.state != CallState::Connected) return false;
    const std::string target = cit->second.target;
    PjsipCall* consult = cit->second.call;
    try {
        pj::CallOpParam op(true);
        entry->call->xferReplaces(*consult, op);
    } catch (pj::Error& e) {
        sip_log("xferReplaces failed: %s", e.info().c_str());
        return false;
    }
    // 通知 UI：咨询结束，进入转接中
    cit->second.active = false;
    impl_->consults.erase(cit);
    if (impl_->listener) impl_->listener->on_consult_state_changed(call_id, CallState::Idle, 0);
    {
        std::lock_guard<std::mutex> lk(entry->call->mtx);
        entry->call->transfer_target = target;
    }
    entry->info.state = CallState::Transferring;
    entry->info.transfer_target = target;
    impl_->emit_call_state(*entry);
    // 咨询腿挂断（pjsua 完成 attended transfer 后会自行结束对端会话）
    try {
        pj::CallOpParam op;
        op.statusCode = PJSIP_SC_OK;
        consult->hangup(op);
    } catch (pj::Error&) {
    }
    impl_->retire_call(consult);
    return true;
}

bool PjsipEngine::cancel_attended_transfer(const std::string& call_id) {
    if (!impl_) return false;
    auto cit = impl_->consults.find(call_id);
    if (cit == impl_->consults.end() || !cit->second.active) return false;
    if (cit->second.call) {
        try {
            pj::CallOpParam op;
            op.statusCode = PJSIP_SC_OK;
            cit->second.call->hangup(op);
        } catch (pj::Error&) {
        }
        impl_->retire_call(cit->second.call);
        cit->second.call = nullptr;
    }
    impl_->consults.erase(cit);
    if (impl_->listener) impl_->listener->on_consult_state_changed(call_id, CallState::Idle, 0);
    CallEntry* entry = impl_->find_call(call_id);
    if (entry) impl_->unhold_primary(*entry);
    return true;
}

void PjsipEngine::tick(int64_t now_ms) {
    if (!impl_) return;
    impl_->now_ms = now_ms > 0 ? now_ms : wall_now_ms();
    impl_->process_events();
    impl_->drain_audio();
    impl_->poll_audio_test();
    impl_->notify_reg_changes();
    impl_->cleanup_calls();
}

const CallInfo* PjsipEngine::call(const std::string& call_id) const {
    if (!impl_) return nullptr;
    auto it = impl_->calls.find(call_id);
    return it == impl_->calls.end() ? nullptr : &it->second.info;
}

std::vector<CallInfo> PjsipEngine::calls() const {
    std::vector<CallInfo> out;
    if (!impl_) return out;
    out.reserve(impl_->calls.size());
    for (const auto& kv : impl_->calls) out.push_back(kv.second.info);
    return out;
}

int PjsipEngine::active_call_count() const {
    if (!impl_) return 0;
    int n = 0;
    for (const auto& kv : impl_->calls) {
        const CallState s = kv.second.info.state;
        if (s == CallState::Incoming || s == CallState::Dialing || s == CallState::Ringing ||
            s == CallState::Connected || s == CallState::Held || s == CallState::Transferring) {
            ++n;
        }
    }
    return n;
}

}  // namespace calldesk::sip
