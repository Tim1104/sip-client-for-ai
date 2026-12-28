# src/updater — 软件更新

任务制更新器：accepted → 下载 → sha256 校验 → drain 通话 → 安装 → 验证 → 失败回滚；只接受 HTTPS；更新器不得硬阻断用户自行替换的二进制（GPLv3 §6）。

- 规范：PRD 7.6、3.3.5 第 5 条
- 里程碑：M6
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 安装器
- `fs_update_platform.{h,cpp}`：`FilesystemUpdatePlatform : IUpdatePlatform` 真实文件系统安装器——在
  `install_root` 上执行 prepare（校验 artifact + 复制到 staging + 写版本标记）/ install（备份旧版本 →
  原子替换）/ verify（版本标记匹配目标版本）/ restore（backup 换回）；发布身份 JSON 编码
  `{version, identity}` 供 journal 持久化 previous/candidate。`AppDeps.install_root` 非空时
  `AppController` 装配本实现（macOS 传 `.app` bundle 路径、Windows/Linux 传可执行目录），否则回退
  `MockUpdatePlatform`（测试/无安装目录）。
- 待平台补充（PRD 7.6.5）：平台特有的解压与安装（dmg 挂载 / msi / deb / AppImage）尚未接入，
  当前把 artifact 原样暂存到 staging 供外部安装命令使用；替换自身二进制后的重启依赖独立更新器
  / 守护进程（`FilesystemUpdatePlatform` 预留 `restart_cmd` 回调，主程序未装配）；macOS 代码签名
  / 公证、Windows 安装包签名的叠加校验待打包流水线落地后补充。
