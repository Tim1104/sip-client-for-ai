# src/ai — AI 对接（PRD 7.3）

- `ai_protocol.{h,cpp}`：零依赖协议编解码
  - Pipecat Protobuf `Frame`（`frames.proto`：text=1 / audio=2 / transcription=3 / message=4 / interruption=5）编解码；
  - RTVI 顶层封装 `{label:"rtvi-ai", type, id, data}` 的构造与解析；
  - 客户端消息：`client-ready`、`send-text`（首句 `Hello!`）、`client-tools.replace`、`llm-function-call-result`；
  - Client Tools 定义（`transfer_to_human` / `transfer_to_contact` / `transfer_to_extension` / `hang_up_call`，不注册 `transfer_to_wakeup_service`）与 `llm-function-call` 解析（剥离 `ctool_` 前缀）；
  - 端点 URL 合并（`agent_id` / `enable_rtvi` / 采样率 / `room_number`）与握手请求头（`Authorization`、`X-SIP-Call-UUID`、`X-SIP-Caller` 仅纯数字）。
- `ai_session.{h,cpp}`：会话状态机（`Idle → Connecting → Handshaking → Active`，重连 `Reconnecting`，终态 `Closed`）
  - 建连时序：30 s 超时 → `client-ready` → 等 `bot-ready` ≤10 s（超时告警继续）→ `client-tools.replace` → 0.5 s → `send-text "Hello!"`；
  - 下行帧处理：RTVI 转写/文本/播报状态/工具调用/致命错误；音频转发与 `first_audio_ms` 统计；
  - 告别语时序：`begin_farewell` 后 2.0 s 无下行音频兜底，或 `bot-stopped-speaking` 后 600 ms 静默窗口（窗口内新音频重置）→ 回调执行转接/挂断；`resume_after_failed_transfer` 恢复接待；
  - 打断：`cancel_response` 发送 Interruption 帧 + 清状态 + 通知清下行缓冲；服务端 `user-started-speaking` 同样触发；
  - AI 无响应 6 s（`timeout_to_human_sec`）→ `on_ai_timeout_to_human`；
  - 通话中非预期断开：1 s / 2 s / 4 s 指数退避最多重连 3 次（`ws_reconnect_max`），握手成功后恢复；耗尽 → `on_ai_failed("backend_disconnected")`；建连失败 → `on_ai_failed("connect_failed")`；
  - 上行音频仅 `Active` 且非告别期间发送（`send_uplink_audio`）。
- `mock_ai_transport.h`：`MockAiTransport` 记录客户端发送帧并注入服务端 RTVI/音频/关闭事件。
- 测试：`tests/test_ai.cpp`（13 组）。
- 尚未接入：真实 WebSocket 传输层（Qt `QWebSocket`，`*_qt.cpp`，需 Qt 6）、`AiController`（把 `AiSession` 与 `CallManager` / 转接 / 工具分发 / 设置与钥匙串串起来）、AI 页 UI。
