# src/ui — 界面层

8 个视图（拨号/通话/记录/录音/联系人/账号/AI/设置）+ 3 个浮层（来电弹屏/转接弹窗/录音抽屉）+ 通用组件。控件命名沿用原型 id（PRD 附录 B）。

## 适配与辅助
- `qt_smtp_sender_qt.*`：`QtSmtpSender` 真实 SMTP 传输（465 SSL / 587 STARTTLS / 25 明文、AUTH PLAIN/LOGIN、证书校验）。
- `ui_util_qt.*`：`collect_sysinfo()` 组装诊断包 `sysinfo.json`（OS/内核/架构/内存/磁盘/网卡 IP 脱敏/音频设备）；
  `write_zip()` 委托 `diagnostics::write_zip_file`。
- 设置页（音频设备）：下拉项由引擎枚举重建（按输入/输出能力过滤，保存设备失效时回退 default 并提示）；
  「测试设备」启动 3 s 自检并轮询结果 Toast（输入电平 % 或未检测到明显输入）。
- 设置页（日志与诊断）：「导出诊断包」走 `AppController::export_diag_bundle`，Toast 显示大小/抓包数/系统信息并打开目录。
- 通话页：声波条由 `AudioLevels` 实时电平驱动（40 ms 定时，仅可见且通话页刷新）。
- 通话详情抽屉：转写导出支持 TXT/SRT；「诊断日志」按单通时间窗（开始 −30 s ～ 结束 +120 s）导出诊断包并 Toast 统计。

- 规范：PRD 4、5.2、6.x
- 里程碑：M0–M2
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）
- 主窗口（`main_window_qt`）：系统托盘 `QSystemTrayIcon`（程序化「C」图标，菜单「显示主窗口/退出」）；
  关闭窗口按 `general.minimize_to_tray` 隐藏到托盘（`setQuitOnLastWindowClosed(false)`），托盘点击恢复；
  来电（弹屏关闭或窗口不可见）与转写完成（`AppController::Listener::on_transcript_ready`）发托盘气泡通知。

