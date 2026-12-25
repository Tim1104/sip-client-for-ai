# src/updater — 软件更新

任务制更新器：accepted → 下载 → sha256 校验 → drain 通话 → 安装 → 验证 → 失败回滚；只接受 HTTPS；更新器不得硬阻断用户自行替换的二进制（GPLv3 §6）。

- 规范：PRD 7.6、3.3.5 第 5 条
- 里程碑：M6
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）
