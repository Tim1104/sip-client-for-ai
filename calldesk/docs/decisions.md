# 决策日志（ADR 摘要）

> 每条已拍板决策只记"结论 + 影响 + 原文位置"；完整理由看 PRD。新增决策请追加到表末并注明日期。

| # | 决策 | 结论要点 | 依据 / 见 |
| --- | --- | --- | --- |
| D1 | 产品范围 | 只做**呼入接待 + 人工外呼**；**不做** CRM 弹屏、AI 外呼/批量外呼、话术模板、移动端、Web 后台、企业/租户名 | PRD 2.1 / 2.2 |
| D2 | 范围原则 | **仅 AI 对接协议与遥测/更新协议**以参考实现 `sip-ai-phone` 为准；界面交互、语音偏好（音色/语言/欢迎语/打断/并发）、人工接管时 AI 继续转写、通话中 ws 重连（≤3 次）、转人工目标+兜底号码均**按本方案**。参考实现的服务端 Agent 策略（营业时间、叫醒、动态分机白黑名单、failover、最大时长/RTP 超时、忙时重定向、transfer_method=api）**不进客户端**；manifest 若下发这些键，仅整份校验保存、不驱动本地行为 | PRD 表头「范围原则」、2.1.1、6.9.1、Q34 |
| D3 | 许可与开源 | 客户端整体 **GPLv3 开源**；SIP 栈用 **PJSIP 2.14+（GPLv2-or-later）**，**不买 Teluu 商业授权**。义务：源码公开（含 pjproject 补丁）、EULA 无附加限制、更新器不硬锁、不走 Mac App Store、同进程无闭源、第一天加 CLA、SBOM/许可扫描。已发布 GPL 版本不可撤回；将来闭源版需买授权或切 baresip + libre | PRD 3.3、3.3.5、Q3 |
| D4 | 凭证位置 | SIP 密码 `#accPass`（账号与线路）；AI 地址/Agent ID/API Key `#aiEndpoint/#aiAgentId/#aiKey`（AI 接入 → 适配器连接）；节点令牌 `#teleToken`（设置 → 遥测）；SMTP 授权码 `#mailPass`（设置 → 邮件推送）。均存钥匙串，生产态不回显明文 | PRD 2.3、6.8、6.9.2、6.10.5、6.10.6 |
| D5 | 企业名称 | **前期移除**：不展示、不同步、不缓存、不预留字段；侧栏与 `#teleOrg` 系列已从原型删除 | PRD 6.10.6、7.4.9、Q37 |
| D6 | 转联系人工具 | 新增 Client Tool **`transfer_to_contact`**，入参 `contact`（姓名或分机号）；候选 = 开启「可接 AI 转人工」的同事 + 队列 8005；匹配顺序 分机精确 → 姓名精确 → 姓名唯一前缀/包含；未命中/歧义返回 error，不进入告别流程；首版遥测 `transfer.trigger=human`、`tool_calls.transfer_to_contact` 单列 | PRD 7.3.8、Q44（待平台确认工具名与枚举） |
| D7 | 人工接管与重连 | 保留「人工接管 + AI 保持连接做实时转写」并可切回；转人工（`transfer_to_human` / `transfer_to_contact`）才 REFER 移出并断 ws；通话中 ws 断线自动重连 1/2/4 s 最多 3 次，仍失败结束并记 `backend_disconnected` | PRD 6.2、6.9.1、7.3.14、Q35 / Q36 |
| D8 | 语音偏好与兜底 | 音色/语言/欢迎语/打断灵敏度等语音与应答项**不在客户端配置**（协议不传，全部由服务端 Agent 决定，PRD Q38），已从「AI 接入」页移除；客户端仅保留并发上限（默认 20，用于 KPI 展示）与兜底号码（本地实现，默认目标全忙或 20 s 无人接听时转接） | PRD 6.9.2、7.3.14、Q38 / Q39 |
| D9 | 遥测协议 | 对齐 sip-relay：基础地址自动拼 `/heartbeat /events /manifest /updates`；`Authorization: Bearer <节点令牌>`；心跳默认 30 s、事件上报默认 60 s；`instance_id` 本地生成持久化；outbox 至少一次、保留 30 天/5 万条；401/403 不停止退避重试 | PRD 7.4 |
| D10 | 更新 | 任务制（`accepted` → 下载校验 sha256 → drain → 安装 → 验证 → 失败回滚），终态不可替换，仅 HTTPS，禁重定向 | PRD 7.6、Q6 / Q7 / Q42 |

## 仍待平台/用户确认（不阻塞开工，按默认实现并标注）

| Q | 事项 | 默认做法 |
| --- | --- | --- |
| Q36 | AI 侧是否支持 ws 重连后会话上下文续接 | 支持则续接；不支持则重连仅恢复音频通道并在 UI/日志标注 |
| Q38 | AI 建连是否支持透传音色/语言/欢迎语 | **已决**：协议不传音色/语言/欢迎语，全部由服务端 Agent 配置；客户端移除「语音与应答」配置块，不本地保存偏好 |
| Q41 | `call.record` 中是否脱敏来电号码/SIP Call-ID | 首版按参考实现上报完整值，脱敏开关预留 |
| Q42 | 桌面三平台更新包类型与通道映射 | 先做全量包 + sha256；包类型（Windows ZIP/MSI、macOS DMG、Linux AppImage/deb）在 M6 前定 |
| Q44 | `transfer_to_contact` 工具名/提示词/`transfer.trigger` 枚举 | 客户端先注册并实现；trigger 报 `human` |
| D11 | 真实传输接入 | 遥测用 `QtRelayHttp`（QtNetwork、环境代理、15 s 超时），AI 用 `QtAiTransport`（QWebSocket + protobuf 帧，ping 20 s 保活），SIP 用 `PjsipEngine`（pjsua2，静态库 + OpenSSL；无 PJSIP 或 `CALLDESK_FORCE_MOCK_SIP=1` 回退 Mock）。为兼容真实 sip-relay/Pipecat：心跳 `runtime` 仅在 linux/windows 输出（其余 null）；`call.record.call_id` 用 `stable_call_uuid` 生成 UUID；`end_reason` 按 outcome 兜底枚举、`in_business_hours` 恒为 bool；`deployment.state` 增加 `python="qt6"`；RTVI `client-ready` 必须携带 `id`（服务端 Pydantic 必填） | PRD 7.3、7.4；实测 relay/Pipecat 服务端校验 |
| D12 | 媒体层音频桥 | PJSIP 会议桥 16 kHz 时钟；每通主通话建 3 个 `AudioMediaPort`（麦克风 tap / 远端 tap / AI TTS 注入，20 ms 节奏、攒帧起播）；咨询腿仅接麦克风↔通话↔扬声器。`set_mute` 断开「麦→通话」上行（tap 仍录本地麦，Q11）；AI 接管期间 `set_uplink_suppressed` 抑制本地上行，人工接管/保持时清空注入队列；仅接通态 `push_remote_audio` 注入。`AudioBridge` 纯逻辑完成录音双声道（左=麦+AI 播报，右=客户）、AI 上行 20/40 ms 切帧、下行重采样与打断清队列；保持期间按墙钟补静音（Q10）。`IAiTransport` 下行音频经 `AiController` 门控（barge-in 停播、`bot-llm-started`/`bot-started-speaking`/切回 AI 接管恢复） | PRD 7.2.3、7.3.10、Q10/Q11/Q17；自检实测左 440 Hz / 右 660 Hz 双声道录音 | 
| D13 | 真实 SMTP 传输 | `QtSmtpSender` 实现 `IMailSender`：QSslSocket 证书校验（VerifyPeer + TLS 1.2+），465 隐式 TLS / 587 STARTTLS（升级后重新 EHLO）/ 25 明文；AUTH PLAIN 优先、500/501/504 回退 LOGIN；RCPT 至少一个接受；CRLF 规范化 + dot-stuffing；发送在工作线程阻塞执行，调用线程 `QEventLoop` 轮询（65 s 超时）；错误分类 auth/network/rejected/smtp/tls 与中文文案；`CALLDESK_OFFLINE=1` 用离线桩；自检 `CALLDESK_SMTP_SELFTEST=host:port:mode` | PRD 6.10.5 / 7.5；本地模拟服务器实测明文发送、535 认证失败、自签 STARTTLS/SSL 判 `tls`、拒连 `network` |
| D14 | DTMF 与音频设备/自检/电平 | DTMF 仅接通态，RFC2833 优先（失败回退 `dialDtmf` SIP INFO），`0-9*#A-D` ≤32 位；音频设备由引擎枚举（`enumDev2`），`audio.input/audio.output` 选择校验设备能力后 `setCaptureDev/setPlaybackDev`，失败回退 default 并记 `AUDIO_DEVICE_APPLY_FAILED`；设备自检 3 s（1 kHz 正弦播放 + 采集 tap 测 RMS → 输入电平‰，无声卡/通话中/运行中拒绝）；声波条由 `AudioBridge` 实时三路电平驱动（40 ms、快攻慢放，未接通/保持归零） | PRD 6.2 / 6.10.1；Mock 与 PJSIP 引擎同契约；真实声卡/PBX 待环境复测 |
| D15 | 诊断包与转写导出 | 诊断包按 PRD 7.7.3 结构由 `diagnostics::build_diag_bundle` 统一生成：手动（最近 `calldesk-*.log` + `incidents/` + 全部 pcap，无磁盘日志回退内存缓冲）与单通（时间窗裁剪日志/AI 事件、pcap 报文级裁剪、脱敏转写）；配置快照移除凭证类键（`*_ref` 保留）并遮蔽 Bearer 令牌；sysinfo IP 保留前两段/前两组（回环原样）；抓包写入 `diagDir/pcap` 并由控制器按 `diag.sip_capture` 打开/关闭；转写导出支持 TXT 与 SRT（`HH:MM:SS,mmm`、说话人前缀），脱敏补充 URL `[链接]` 与邮箱 `[邮箱]` | PRD 7.7.3 / 7.7.2 / 6.6；单测 zip/diag_bundle/脱敏/SRT |
| D16 | AI 摘要与实时洞察（本地兜底） | 协议 7.3 无 summary/insight 下行消息（Q1 未覆盖项），AI 端不下发摘要。按 Q2「AI 端不提供则另接服务」落地本地规则：`transcription::generate_summary`（意图/情绪含首尾变化/关键信息[工单号·订单号·脱敏电话·金额]/规则后续动作）在通话结束落库时填充 `TranscriptSummary`；`generate_insight_text` 实时生成通话页「实时洞察」（意图+情绪+最新实体）。纯规则零依赖，可单测 | PRD 7.2.4 / 6.9.1 / Q2；`tests/test_summary.cpp` |
| D17 | 更新器真实安装器 | `FilesystemUpdatePlatform`（`updater/fs_update_platform`）在 `install_root` 上执行 prepare（校验+staging+版本标记）/install（备份+原子替换）/verify（版本标记匹配）/restore（回滚）；发布身份 JSON `{version,identity}`。`AppDeps.install_root` 非空装配（macOS `.app`、Windows/Linux 可执行目录），否则回退 Mock。解压/平台安装命令与重启、代码签名/公证仍待平台流水线（PRD 7.6.5 待平台补充） | PRD 7.6.3 / 7.6.5；`tests/test_updater.cpp` 增 2 组 |
| D18 | 系统托盘与桌面通知 | `QSystemTrayIcon`（程序化图标）+ `general.minimize_to_tray` 关闭窗口隐藏到托盘（`setQuitOnLastWindowClosed(false)`，托盘菜单「显示主窗口/退出」）；来电（弹屏关闭或窗口不可见）与转写完成（`Listener::on_transcript_ready`）发托盘气泡；`AppController` 落库成功后回调 `on_transcript_ready` | PRD 6.10.6 / 7.2.4；`notify.incoming_popup/transcript_done` 生效 |
| D19 | 开机自启（真实实现） | 新增 `autostart/` 平台抽象 `IAutostartPlatform`（enable/disable/is_enabled/supported）+ `LaunchdAutostartPlatform`（macOS：`~/Library/LaunchAgents/com.calldesk.calldesk.plist`，`RunAtLoad` + `ProcessType=Interactive`，登录即运行；纯 C++17 无 Qt）。`AppDeps.exec_path` 非空装配真实平台、否则 Mock；`AppController::apply_autostart_setting()` 按 `general.launch_at_login` 注册/注销，`on_settings_changed("general")` 触发。Windows 注册表 Run / Linux XDG autostart 未实现（enable 返回 `unsupported_platform`）。全局热键、AI 摘要/洞察、崩溃上报按用户决策暂缓 | PRD 6.10.4；`tests/test_autostart.cpp` 增 4 组 |
| D20 | 界面国际化（Qt tr + .ts/.qm） | UI 文案统一走 `QCoreApplication::translate("calldesk", …)`（视图类无 `Q_OBJECT`，`tr()` 上下文会落到 QObject 导致翻译查不到，故统一显式 context）；lupdate 提取到 `i18n/calldesk_zh_CN.ts` / `calldesk_en.ts`（936 条），lrelease 编译 `.qm` 随构建部署到 `<exe>/translations/`。`main_qt` 按 `general.language`（zh-CN / en）加载 `calldesk_en.qm`，搜索 `<exe>/translations`、`<bundle>/Resources/translations`、`:/translations`。en 为 P2 全量（PRD 9.4）；`cmake --build . --target update_translations` 增量提取 | PRD 9.4；设置页「界面语言」开关 |
