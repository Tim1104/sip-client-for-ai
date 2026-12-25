# src/media — 媒体与录音

设备枚举与热插拔、AEC/NS/AGC、混音与重采样、双声道 WAV 录音落盘、电平表、AI 音频注入/播放/打断清队列。

- 规范：PRD 7.2
- 里程碑：M1–M3
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 实现

- `recording_manager.*` / `wav_writer.*`：双声道 WAV 落盘、.part 原子重命名、暂停写静音、崩溃修复（PRD 7.2.3）。
- `pcm_resampler.*`：`PcmResampler` 流式线性插值重采样（跨块保持相位，无累计漂移），以及 PCM16LE 字节/采样互转
  （多声道取平均混单声道）与 int16 饱和加法。
- `audio_bridge.*`：`AudioBridge` 纯逻辑编排（无 I/O，便于单测）：
  - 录音双声道：左 = 本地麦 tap + AI 播报（饱和混合），右 = 远端客户 tap，以远端缓冲为时钟成对输出；
  - AI 上行：仅客户音频，重采样到 `ai.sample_rate_up` 后按 `ai.frame_ms`（20/40 ms）切帧（PCM16LE）；
  - AI 下行：TTS 重采样到通话采样率（16 kHz 会议桥时钟），同时供引擎注入远端与混入录音左声道；
  - `flush_ai()`（打断）清空待播与录音侧 AI 缓冲；`discard_pending()`（保持/转接）丢弃 tap 缓冲避免恢复突发；
  - 实时电平 `AudioLevels{microphone, remote, ai}`：`pcm_rms_level()`（RMS/23170 截到 1.0），三路分别由
    `on_capture / on_remote / on_ai_downlink` 更新，`flush_ai()` 清 AI、`reset()` 清全部；通话页声波条据此驱动
    （40 ms 刷新、快攻慢放，未接通/保持归零）。

> 引擎音频契约见 `sip/sip_engine.h` 的 `SipAudioListener` 与 `ISipEngine::push_remote_audio / flush_remote_audio /
> set_uplink_suppressed`；保持期间录音由 `AppController::pump_audio()` 按墙钟补静音保持时间轴（Q10/Q11）。
