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
  完成时 `xferReplaces`，取消/失败自动恢复主叫）、来电并发超限回 486 Busy Here、音频经 pjsua 会议桥自动接声卡。
- 线程模型：pjsua 回调线程只投递事件队列，主线程在 `tick()` 排空并回调 `SipEventListener`；
  注册状态由注册回调直接写入（互斥锁 + 条件变量），`test_connection()` 阻塞等待 REGISTER 结果（≤8 s）。
- 已知限制：`set_mute` 目前仅记录状态（媒体端口静音待媒体层接入）；STUN/ICE 使用 pjsua 默认配置；
  TLS 传输创建依赖 pjsua 内置 TLS（无客户端证书时按 pjproject 行为可能拒绝握手）；咨询转的 `xferReplaces`
  后立即挂断咨询腿，依赖对端 PBX 完成 Replaces 流程。
- 联调环境变量：`CALLDESK_NET_DEBUG=1` 输出 `[sip]` 调试日志与 pjsua 详细日志；`CALLDESK_SIP_NO_AUDIO=1`
  禁用声卡（无声卡 CI/联调用）；`CALLDESK_FORCE_MOCK_SIP=1` 强制 Mock 引擎；
  `CALLDESK_SIP_SELFTEST=reg|<号码>` 启动应用后自动等待注册并做连接测试/呼出联调。
