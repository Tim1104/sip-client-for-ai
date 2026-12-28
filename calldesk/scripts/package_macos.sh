#!/bin/sh
# macOS 打包：把 build-qt/calldesk.app 复制为 "CallDesk AI.app"，用 macdeployqt 拷入 Qt 框架/插件/依赖库，
# 清理未用插件、ad-hoc 签名，产出 zip 与 dmg（输出到 <repo>/../dist，不入库）。
#
# 用法：
#   ./scripts/package_macos.sh
# 环境变量（可选）：
#   QTDIR=/path/to/Qt/6.8.3/macos   Qt 安装前缀（含 bin/macdeployqt）；未设置时尝试 PATH 中的 macdeployqt
#   BUILD_DIR=build-qt              构建目录（需已构建 calldesk 目标）
#   DIST_DIR=../dist                输出目录
#   CODESIGN_IDENTITY=-             签名标识（默认 ad-hoc "-"；正式发布用 Developer ID 并加 --options runtime）
set -eu

cd "$(dirname "$0")/.."
ROOT="$(pwd)"
BUILD_DIR="${BUILD_DIR:-build-qt}"
DIST_DIR="${DIST_DIR:-$ROOT/../dist}"
CODESIGN_IDENTITY="${CODESIGN_IDENTITY:--}"

APP_SRC="$ROOT/$BUILD_DIR/calldesk.app"
APP_NAME="CallDesk AI.app"
OUT_APP="$DIST_DIR/macOS/$APP_NAME"

[ -d "$APP_SRC" ] || { echo "找不到 $APP_SRC，请先构建 calldesk 目标（cmake --build $BUILD_DIR --target calldesk）" >&2; exit 1; }

if [ -n "${QTDIR:-}" ]; then
    MACDEPLOYQT="$QTDIR/bin/macdeployqt"
    QT_PLUGINS="$QTDIR/plugins"
else
    MACDEPLOYQT="$(command -v macdeployqt || true)"
    QT_PLUGINS=""
fi
[ -n "$MACDEPLOYQT" ] && [ -x "$MACDEPLOYQT" ] || {
    echo "找不到 macdeployqt：请设置 QTDIR（如 /path/to/Qt/6.8.3/macos）或把 Qt bin 加入 PATH" >&2
    exit 1
}
# Qt 插件目录（用于补拷 offscreen/minimal 平台插件，便于离屏自检）
if [ -z "$QT_PLUGINS" ]; then
    QT_PLUGINS="$("$MACDEPLOYQT" -query 2>/dev/null | sed -n 's/^QT_INSTALL_PLUGINS://p' || true)"
fi

mkdir -p "$DIST_DIR/macOS"
rm -rf "$OUT_APP"
cp -R "$APP_SRC" "$OUT_APP"

echo "== macdeployqt"
"$MACDEPLOYQT" "$OUT_APP" -always-overwrite || true

# 拷贝翻译资源（macdeployqt 不会自动处理 .qm）：运行时搜索 <bundle>/Contents/MacOS/translations 与 Resources/translations
if [ -d "$APP_SRC/Contents/MacOS/translations" ]; then
    mkdir -p "$OUT_APP/Contents/MacOS/translations"
    cp -f "$APP_SRC"/Contents/MacOS/translations/*.qm "$OUT_APP/Contents/MacOS/translations/" 2>/dev/null || true
fi

# 清理：未用且依赖缺失的 SQL 驱动插件（只保留 qsqlite；应用不用 odbc/psql/mimer）
rm -f "$OUT_APP/Contents/PlugIns/sqldrivers/libqsqlodbc.dylib" \
      "$OUT_APP/Contents/PlugIns/sqldrivers/libqsqlpsql.dylib" \
      "$OUT_APP/Contents/PlugIns/sqldrivers/libqsqlmimer.dylib"

# 补拷 offscreen/minimal 平台插件（macdeployqt 默认只拷 cocoa；离屏截图/自动化自检需要）
if [ -n "$QT_PLUGINS" ] && [ -d "$QT_PLUGINS/platforms" ]; then
    mkdir -p "$OUT_APP/Contents/PlugIns/platforms"
    for p in libqoffscreen.dylib libqminimal.dylib; do
        [ -f "$QT_PLUGINS/platforms/$p" ] && cp -f "$QT_PLUGINS/platforms/$p" "$OUT_APP/Contents/PlugIns/platforms/$p"
    done
fi

echo "== codesign ($CODESIGN_IDENTITY)"
codesign --force --deep --sign "$CODESIGN_IDENTITY" "$OUT_APP"
codesign --verify --deep --strict "$OUT_APP"

VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$OUT_APP/Contents/Info.plist" 2>/dev/null || echo "0.0.0")"
ARCH="$(uname -m)"
STAGE="$DIST_DIR/CallDesk-AI-$VERSION-macOS-$ARCH"
ZIP_PATH="$STAGE.zip"
DMG_PATH="$STAGE.dmg"

echo "== zip"
rm -f "$ZIP_PATH"
(cd "$DIST_DIR/macOS" && ditto -c -k --keepParent "$APP_NAME" "$ZIP_PATH")

echo "== dmg"
rm -f "$DMG_PATH"
hdiutil create -volname "CallDesk AI $VERSION" -srcfolder "$DIST_DIR/macOS" -ov -format UDZO "$DMG_PATH" >/dev/null

echo "== 完成"
du -sh "$OUT_APP" "$ZIP_PATH" "$DMG_PATH"
echo "应用：$OUT_APP"
echo "压缩包：$ZIP_PATH"
echo "镜像：$DMG_PATH"
