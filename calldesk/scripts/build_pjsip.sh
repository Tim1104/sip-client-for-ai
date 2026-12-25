#!/bin/sh
# 构建 PJSIP 2.14+（GPLv2-or-later）到 calldesk/third_party/pjsip。
# 客户端整体 GPLv3 开源，使用 GPL 版 pjproject 无需 Teluu 商业授权（PRD 3.3.5）。
# 用法：./calldesk/scripts/build_pjsip.sh [版本，默认 2.14.1]
set -eu

VERSION="${1:-2.14.1}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT="$ROOT/third_party/pjsip"
WORK="$ROOT/third_party/.pjsip-src"
TARBALL="pjproject-${VERSION}.tar.bz2"
# 直接走 codeload（GitHub archive 302 在某些代理下会挂起）；文件名沿用 .tar.bz2 以兼容旧缓存
URL="https://codeload.github.com/pjsip/pjproject/tar.gz/refs/tags/${VERSION}"

if [ -f "$OUT/lib/libpjproject.a" ] || [ -f "$OUT/lib/libpjproject.dylib" ] || [ -f "$OUT/lib/libpjproject.so" ]; then
    echo "PJSIP 已安装在 $OUT（如需重建请先删除该目录）"
    exit 0
fi

mkdir -p "$ROOT/third_party" "$WORK"
if [ ! -f "$WORK/$TARBALL" ]; then
    echo "下载 pjproject ${VERSION}…"
    if command -v curl >/dev/null 2>&1; then
        curl -fL "$URL" -o "$WORK/$TARBALL"
    else
        wget "$URL" -O "$WORK/$TARBALL"
    fi
fi

tar -xzf "$WORK/$TARBALL" -C "$WORK"
SRC="$WORK/pjproject-${VERSION}"
cd "$SRC"

# 开启 TLS（OpenSSL）与视频关闭；静态库便于三平台打包
SSL_ARG=""
if [ -n "${OPENSSL_ROOT:-}" ] && [ -d "${OPENSSL_ROOT}/include" ]; then
    SSL_ARG="--with-ssl=${OPENSSL_ROOT}"
elif [ -d /opt/homebrew/opt/openssl@3/include ]; then
    SSL_ARG="--with-ssl=/opt/homebrew/opt/openssl@3"
elif [ -d /usr/local/opt/openssl@3/include ]; then
    SSL_ARG="--with-ssl=/usr/local/opt/openssl@3"
fi
./configure --prefix="$OUT" \
    ${SSL_ARG} \
    --disable-video \
    --disable-sdl \
    --disable-ffmpeg \
    --disable-v4l2 \
    --disable-openh264 \
    --disable-libwebrtc \
    --enable-shared=no \
    CFLAGS="-fPIC ${CFLAGS:-}" CXXFLAGS="-fPIC ${CXXFLAGS:-}"

make dep -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
make install

echo "PJSIP ${VERSION} 已安装到 $OUT"
echo "然后运行：cmake -S $ROOT -B $ROOT/build -DCMAKE_PREFIX_PATH=$OUT && cmake --build $ROOT/build"
