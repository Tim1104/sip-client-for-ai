# tests — 测试

- `rules_test.cpp`：M0 已实现的核心规则单测（AI 连接校验、遥测地址、兜底号码/触发条件/并发、转人工候选、`transfer_to_contact` 解析、`transfer_to_extension` 校验），63 条断言，不依赖 Qt/PJSIP/网络。
- 运行：`./tests/run_tests.sh`（或 CMake `ctest`）。
- M1 起增补：协议解析、状态机、Mock 适配器集成测试；UI 冒烟。
- 规范：PRD 11.3 测试种子 T01–T30。
