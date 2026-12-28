#!/bin/sh
# Linux 打包：收集 Qt 运行时与依赖（优先 linuxdeployqt，否则手动拷贝），补翻译与许可，产出 tar.gz 与 AppImage。
#
# 用法：
#   ./scripts/package_linux.sh
# 环境变量（可选）：
#   QTDIR=/path/to/Qt/6.8.3/gcc_64   Qt 安装前缀（含 lib/libQt6*.so 与 plugins）
#   BUILD_DIR=build-qt                构建目录（需已构建 calldesk 目标）
#   DIST_DIR=../dist                  输出目录
#   ARCH=x86_64                       架构（默认 $(uname -m)）
#   LINUXDEPLOYQT=/path/to/linuxdeployqt   可选；提供时自动收集依赖并生成 AppImage
set -eu

cd "$(dirname "$0")/.."
ROOT="$(pwd)"
BUILD_DIR="${BUILD_DIR:-build-qt}"
DIST_DIR="${DIST_DIR:-$ROOT/../dist}"
ARCH="${ARCH:-$(uname -m)}"

BIN_SRC="$ROOT/$BUILD_DIR/calldesk"
[ -f "$BIN_SRC" ] || { echo "找不到 $BIN_SRC，请先在 Linux 构建 calldesk 目标" >&2; exit 1; }

STAGE="$DIST_DIR/linux/CallDesk-AI"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -f "$BIN_SRC" "$STAGE/calldesk"

# 拷贝翻译资源（运行时搜索 <exe 目录>/translations）
if [ -d "$ROOT/$BUILD_DIR/translations" ]; then
    mkdir -p "$STAGE/translations"
    cp -f "$ROOT"/"$BUILD_DIR"/translations/*.qm "$STAGE/translations/" 2>/dev/null || true
fi

# 许可与第三方声明
cp -f "$ROOT/LICENSE" "$STAGE/" 2>/dev/null || true
cp -f "$ROOT/COPYING.PJSIP" "$STAGE/" 2>/dev/null || true
cp -f "$ROOT/THIRD-PARTY-NOTICES.md" "$STAGE/" 2>/dev/null || true
cp -f "$ROOT/README.md" "$STAGE/" 2>/dev/null || true

# 优先用 linuxdeployqt 收集 Qt 依赖并生成 AppImage
LINUXDEPLOYQT="${LINUXDEPLOYQT:-$(command -v linuxdeployqt || true)}"
QTDIR="${QTDIR:-}"
VERSION="0.1.0"

if [ -n "$LINUXDEPLOYQT" ]; then
    echo "== linuxdeployqt"
    [ -n "$QTDIR" ] && export LD_LIBRARY_PATH="$QTDIR/lib:$LD_LIBRARY_PATH"
    "$LINUXDEPLOYQT" "$STAGE/calldesk" -appimage -bundle-non-qt-libs -no-translations
    mv -f "$DIST_DIR/linux"/*.AppImage "$DIST_DIR/CallDesk-AI-$VERSION-linux-$ARCH.AppImage" 2>/dev/null || true
else
    echo "未找到 linuxdeployqt，改用手动拷贝 Qt 库（需 QTDIR 指定 Qt 安装前缀）"
    [ -n "$QTDIR" ] || { echo "请设置 QTDIR（含 lib/libQt6*.so 与 plugins）或安装 linuxdeployqt" >&2; exit 1; }
    mkdir -p "$STAGE/lib" "$STAGE/plugins"
    cp -f "$QTDIR"/lib/libQt6Core.so.6 "$QTDIR"/lib/libQt6Gui.so.6 \
          "$QTDIR"/lib/libQt6Widgets.so.6 "$QTDIR"/lib/libQt6Network.so.6 \
          "$QTDIR"/lib/libQt6WebSockets.so.6 "$QTDIR"/lib/libQt6Sql.so.6 \
          "$QTDIR"/lib/libQt6Multimedia.so.6 "$QTDIR"/lib/libQt6DBus.so.6 \
          "$QTDIR"/lib/libQt6XcbQpa.so.6 "$STAGE/lib/" 2>/dev/null || true
    # Qt 官方二进制包自带 ICU（libicuuc/libicui18n/libicudata），Ubuntu 系统可能版本不同，随包发布
    cp -f "$QTDIR"/lib/libicuuc.so.73 "$QTDIR"/lib/libicui18n.so.73 \
          "$QTDIR"/lib/libicudata.so.73 "$STAGE/lib/" 2>/dev/null || true
    cp -R "$QTDIR"/plugins/platforms "$STAGE/plugins/" 2>/dev/null || true
    cp -R "$QTDIR"/plugins/sqldrivers "$STAGE/plugins/" 2>/dev/null || true
    cp -R "$QTDIR"/plugins/multimedia "$STAGE/plugins/" 2>/dev/null || true
    cp -R "$QTDIR"/plugins/imageformats "$STAGE/plugins/" 2>/dev/null || true
    cp -R "$QTDIR"/plugins/iconengines "$STAGE/plugins/" 2>/dev/null || true
    # 启动脚本：设置 LD_LIBRARY_PATH 与插件路径
    cat > "$STAGE/calldesk.sh" <<'SH'
#!/bin/sh
DIR="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="$DIR/lib:$LD_LIBRARY_PATH"
export QT_PLUGIN_PATH="$DIR/plugins"
exec "$DIR/calldesk" "$@"
SH
    chmod +x "$STAGE/calldesk.sh"
fi

# tar.gz
TAR_PATH="$DIST_DIR/CallDesk-AI-$VERSION-linux-$ARCH.tar.gz"
rm -f "$TAR_PATH"
tar -C "$DIST_DIR/linux" -czf "$TAR_PATH" "CallDesk-AI"

echo "== 完成"
du -sh "$STAGE" "$TAR_PATH"
echo "安装目录：$STAGE"
echo "压缩包：$TAR_PATH"
[ -f "$DIST_DIR/CallDesk-AI-$VERSION-linux-$ARCH.AppImage" ] && echo "AppImage：$DIST_DIR/CallDesk-AI-$VERSION-linux-$ARCH.AppImage"
