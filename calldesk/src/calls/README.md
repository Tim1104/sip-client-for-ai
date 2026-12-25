# src/calls — 通话编排

- `CallManager`（`call_manager.{h,cpp}`）：单活动通话状态机（PRD 7.2.1 / Q13），把 SIP 适配层事件（`ISipEngine` / `SipEventListener`）编排为产品行为：
  - 人工外呼（PRD 6.1）：号码消毒/校验、线路已启用且已注册、按线路前缀加号（3–6 位分机不加，Q18）、写 `call_records`；
  - 来电（PRD 6.3）：振铃弹屏数据（联系人、第 N 次来电）、接听（AI / 人工）/ 拒接 / 35 s 超时未接；自动接待策略（AI 自动接待 > 来电自动接听）；
  - 通话中（PRD 6.2）：静音、保持、录音状态、AI 接管/人工接管状态（`set_ai_mode` / `set_ws_connected`，由 M4 AI 控制器调用）；
  - 转接（PRD 6.4）：盲转 REFER、咨询转（保持客户→呼叫目标→完成/取消）、失败恢复；转接成功记 `transferred`；
  - 结束时按 PRD 7.3.11 映射 `result / outcome / end_reason` 并落库（`CallRecordRepository`）。
- 依赖：`sip/ISipEngine`、`records/CallRecordRepository`、`storage/SettingsStore`、`core/`。
- 测试：`tests/test_calls.cpp`（使用 `MockSipEngine` + `FakeClock`，无网络/无 PJSIP）。
- 后续：M3 录音管线监听 `CallManagerListener`；M4 AI 会话控制器在接通/挂断时创建/关闭 ws 并调用 `set_ws_connected` / `set_ai_mode`。
