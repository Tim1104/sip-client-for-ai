# src/sip — SIP 适配层

PJSIP 2.14+（GPL 版）封装：账号/注册/呼叫/保持/盲转 REFER/咨询转/DTMF/媒体 tap；业务层不得直接引用 PJSIP 类型。

- 规范：PRD 3.2、3.3.5、6.8、7.1
- 里程碑：M1
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 实现

- `mock_sip_engine.*`：无 PJSIP/无网络环境的完整 Mock（自动化测试与演示默认使用）。
- `pjsip_engine.*`：真实引擎（`PjsipEngine : ISipEngine`，pjsua2 封装，GPLv2-or-later）。仅当 CMake 找到 PJSIP
  （`third_party/pjsip` 或 `PJSIP_ROOT`）且启用 `CALLDESK_WITH_PJSIP=ON` 时编入；`AppController` 在
  `CALLDESK_HAVE_PJSIP` 下优先创建真实引擎，初始化失败或设置 `CALLDESK_FORCE_MOCK_SIP=1` 时回退 Mock。

### 构建 PJSIP

```sh
./scripts/build_pjsip.sh 2.14.1   # 源码经 codeload 下载，静态库安装到 third_party/pjsip（不入库）
cmake -S . -B build -DCALLDESK_WITH_PJSIP=ON
```

`FindPJSIP.cmake` 支持带目标三元组后缀的静态库（如 macOS 的 `libpjsua2-arm-apple-darwin23.6.0.a`），
自动链接 OpenSSL（TLS/SRTP 需要）与平台音频框架；`CMakeLists.txt` 同时注入 `PJ_AUTOCONF` 与字节序定义。

### 真实引擎能力与边界

- 已接入：多账号注册/注销/重注册（摘要鉴权、自动 401/407/423 重试）、单活动通话呼入/呼出、接听/拒接 486|603/挂断、
  保持/恢复（re-INVITE）、盲转 REFER（`onCallTransferStatus` → 202/最终结果）、咨询转（保持主叫 + 新建咨询腿，
  完成时 `xferReplaces`，取消/失败自动恢复主叫）、来电并发超限回 486 Busy Here。
- 媒体层（PRD 7.2.3 / 7.3.10）：每通主通话在 16 kHz 会议桥上创建三个 `AudioMediaPort`——
  `cd-cap`（本地麦 tap）、`cd-rem`（远端客户 tap，含静音帧补零保持时间轴）、`cd-inj`（AI TTS 注入通话，
  `onFrameRequested` 按 20 ms 节奏取队列、不足一帧先攒帧避免起播顿挫）；`aud_med → 扬声器` 正常播放，
  `cd-inj → 扬声器` 便于坐席监听 AI 播报；咨询腿只接 `麦克风 ↔ 通话 ↔ 扬声器`（无 tap/注入）。
  `set_mute` 为真实静音（断开「麦克风 → 通话媒体」上行，tap 仍采集本地麦，录音与转写不受影响）；`set_uplink_suppressed`
  在 AI 接管期间抑制本地上行；`push_remote_audio / flush_remote_audio` 仅在接通态向客户注入/清空 AI 音频。
  tap 帧经主线程 `tick()` 派发 `SipAudioListener`（`on_sip_capture_audio / on_sip_remote_audio`）。
- 线程模型：pjsua 回调线程只投递事件队列，主线程在 `tick()` 排空并回调 `SipEventListener`；
  注册状态由注册回调直接写入（互斥锁 + 条件变量），`test_connection()` 阻塞等待 REGISTER 结果（≤8 s）。
- DTMF 与音频设备（PRD 6.2 / 6.10.1）：
  - `ISipEngine::send_dtmf(call_id, digits)`：仅接通态；pjsua2 `Call::sendDtmf`（`RFC2833` 优先，失败回退
    `dialDtmf` SIP INFO）；合法字符 `0-9*#A-D` 最多 32 位（`account_rules::is_valid_dtmf_digits / normalize_dtmf_digits`）。
  - `ISipEngine::audio_devices()` 枚举（pjsua2 `enumDev2`，id=设备编号）；`apply_audio_devices(input, output)` 校验
    设备存在与输入/输出能力后 `setCaptureDev/setPlaybackDev`（无音频时仅记录选择）；失败保持原选择。
  - `start_audio_test(duration_ms)` / `audio_test_result()`：设备自检——创建 1 kHz 正弦 `ToneSourcePort` 接播放设备，
    采集设备接 `TapSinkPort` 计算 RMS（满幅 23170 → 0..1000‰）得输入电平；运行中/无声卡/通话中拒绝重复启动。
  - Mock 引擎同样实现以上契约供单测（`tests/test_audio.cpp`）。
- 已知限制：会议桥音频电平表/设备热插拔待接入；
  STUN/ICE 使用 pjsua 默认配置；
  TLS 传输创建依赖 pjsua 内置 TLS（无客户端证书时按 pjproject 行为可能拒绝握手）；咨询转的 `xferReplaces`
  后立即挂断咨询腿，依赖对端 PBX 完成 Replaces 流程。
- 真实 PBX 联调待办：DTMF 发送与音频设备枚举/自检需在真实声卡与 PBX 环境复测（当前仅 Mock 单测与编译验证）。
- 联调环境变量：`CALLDESK_NET_DEBUG=1` 输出 `[sip]` 调试日志与 pjsua 详细日志；`CALLDESK_SIP_NO_AUDIO=1`
  禁用声卡（无声卡 CI/联调用）；`CALLDESK_FORCE_MOCK_SIP=1` 强制 Mock 引擎；
  `CALLDESK_SIP_SELFTEST=reg|<号码>` 启动应用后自动等待注册并做连接测试/呼出联调。
