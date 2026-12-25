# src/app — 应用入口

启动、单实例、托盘、窗口与标题栏（三平台外观）、主题 tokens、i18n 骨架。

- 规范：PRD 5.1/5.4、6.10.4
- 里程碑：M0–M1
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 部署配置导入（`--apply-env`）

```bash
./calldesk --apply-env /path/to/deploy.env
```

把 `.env` 形式的 `KEY=VALUE` 写入当前数据目录（`CALLDESK_DATA_DIR` 或平台默认目录）后退出，不弹窗：
- `SIP_SERVER_HOST/PORT/USERNAME/PASSWORD/DOMAIN` → 创建或更新 PBX 线路（默认外呼，密码进钥匙串）；
- `PIPECAT_SERVER_URL/API_KEY/AGENT_ID`（或 `PIPECAT_PERSONA_ID`）→ AI 接入配置（API Key 进钥匙串）；
- `RELAY_BASE_URL/NODE_TOKEN`、`RELAY_HEARTBEAT_INTERVAL_SECONDS/REPORT_INTERVAL_SECONDS` → 启用遥测并写入间隔（令牌进钥匙串）。

导入模式下不写入演示种子账户；不打印任何密码 / API Key / 节点令牌。
