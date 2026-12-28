# Windows 打包：用 windeployqt 收集 Qt 运行时/插件，拷贝翻译资源与许可文件，产出 zip。
# 在 Windows 上以 PowerShell 运行（需已构建 calldesk.exe，且 Qt bin 在 PATH 或指定 QTDIR）。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File scripts/package_windows.ps1
# 环境变量（可选）：
#   QTDIR=C:\Qt\6.8.3\msvc2022_64    Qt 安装前缀（含 bin\windeployqt.exe）
#   BUILD_DIR=build-qt                构建目录（需已构建 calldesk 目标）
#   DIST_DIR=..\dist                  输出目录
#   ARCH=x64                          架构（默认 x64）

$ErrorActionPreference = "Stop"

$ROOT = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$BUILD_DIR = if ($env:BUILD_DIR) { $env:BUILD_DIR } else { "build-qt" }
$DIST_DIR = if ($env:DIST_DIR) { $env:DIST_DIR } else { (Join-Path (Split-Path -Parent $ROOT) "dist") }
$ARCH = if ($env:ARCH) { $env:ARCH } else { "x64" }

$EXE_SRC = Join-Path $ROOT (Join-Path $BUILD_DIR "calldesk.exe")
if (-not (Test-Path $EXE_SRC)) {
    Write-Error "找不到 $EXE_SRC，请先在 Windows 构建 calldesk 目标"
    exit 1
}

# 定位 windeployqt
$WINDEPLOYQT = $null
if ($env:QTDIR) {
    $WINDEPLOYQT = Join-Path $env:QTDIR "bin\windeployqt.exe"
} else {
    $WINDEPLOYQT = (Get-Command windeployqt -ErrorAction SilentlyContinue).Source
}
if (-not $WINDEPLOYQT -or -not (Test-Path $WINDEPLOYQT)) {
    Write-Error "找不到 windeployqt：请设置 QTDIR 或把 Qt bin 加入 PATH"
    exit 1
}

$STAGE = Join-Path $DIST_DIR "windows\CallDesk-AI"
if (Test-Path $STAGE) { Remove-Item $STAGE -Recurse -Force }
New-Item -ItemType Directory -Force -Path $STAGE | Out-Null

# 拷贝可执行文件
Copy-Item $EXE_SRC (Join-Path $STAGE "calldesk.exe")

Write-Host "== windeployqt"
& $WINDEPLOYQT --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-virtualkeyboard `
    --compiler-runtime (Join-Path $STAGE "calldesk.exe") | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Warning "windeployqt 返回 $LASTEXITCODE（可能缺部分插件）" }

# 拷贝翻译资源（windeployqt --no-translations 跳过 Qt 自带翻译，我们只部署应用自己的 .qm）
$QM_SRC = Join-Path $ROOT (Join-Path $BUILD_DIR "translations")
if (Test-Path $QM_SRC) {
    New-Item -ItemType Directory -Force -Path (Join-Path $STAGE "translations") | Out-Null
    Copy-Item (Join-Path $QM_SRC "*.qm") (Join-Path $STAGE "translations")
}

# 许可与第三方声明（GPL 合规：随包发布源码授权与第三方组件说明）
Copy-Item (Join-Path $ROOT "LICENSE") $STAGE -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ROOT "COPYING.PJSIP") $STAGE -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ROOT "THIRD-PARTY-NOTICES.md") $STAGE -ErrorAction SilentlyContinue
Copy-Item (Join-Path $ROOT "README.md") $STAGE -ErrorAction SilentlyContinue

# 版本号（从项目默认 0.1.0；可从构建产物读取，这里用 CMake 项目版本）
$VERSION = "0.1.0"
$ZIP_PATH = Join-Path $DIST_DIR "CallDesk-AI-$VERSION-windows-$ARCH.zip"
if (Test-Path $ZIP_PATH) { Remove-Item $ZIP_PATH -Force }

Write-Host "== zip"
Compress-Archive -Path (Join-Path $STAGE "*") -DestinationPath $ZIP_PATH -Force

Write-Host "== 完成"
Write-Host "安装目录：$STAGE"
Write-Host "压缩包：$ZIP_PATH"
