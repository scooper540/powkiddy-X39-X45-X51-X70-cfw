#!/bin/bash
# Cross-build the libraries needed by steward-fu's NDS SDL2 layer for the
# Powkiddy X39 Pro (ATM7051, Cortex-A9, armhf, glibc 2.25).
# Everything is installed in ./deps (nothing is written to the sysroot).
set -e
set -o pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
PROJECT="$HERE/.."
cd "$PROJECT"
source ./set_env.sh
unset DESTDIR

DEPS="$HERE/deps"
SRC="$HERE/src"
BUILD="$HERE/build"
NDS="$PROJECT/nds"
J=$(nproc)
mkdir -p "$DEPS" "$BUILD"

export CFLAGS="$CFLAGS -Os -fPIC -I$DEPS/include"
export CXXFLAGS="$CFLAGS"
export CPPFLAGS="-I$DEPS/include"
export LDFLAGS="$LDFLAGS -L$DEPS/lib -Wl,-rpath-link,$DEPS/lib"
export PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig"
export PKG_CONFIG_PATH=
export PKG_CONFIG_SYSROOT_DIR=
HOSTOPT="--host=arm-linux-gnueabihf --prefix=$DEPS"
export PATH="$SYSROOT/bin:$PATH"

done_mark() { touch "$BUILD/.$1.done"; }
is_done() { [ -f "$BUILD/.$1.done" ]; }

# zlib -------------------------------------------------------------------
if ! is_done zlib; then
    rm -rf "$BUILD/zlib-1.2.8" && tar -C "$BUILD" -xf "$PROJECT/zlib-1.2.8.tar.xz"
    cd "$BUILD/zlib-1.2.8"
    CHOST=arm-linux-gnueabihf LDSHARED="$CC -shared -Wl,-soname,libz.so.1,--version-script,zlib.map" ./configure --prefix="$DEPS"
    make -j$J && make install || exit 1
    done_mark zlib
fi

# libpng -----------------------------------------------------------------
if ! is_done png; then
    rm -rf "$BUILD/lpng1655" && unzip -q -o "$PROJECT/lpng1655.zip" -d "$BUILD"
    cd "$BUILD/lpng1655"
    ./configure $HOSTOPT --enable-shared --disable-static --enable-arm-neon=no
    make -j$J && make install || exit 1
    done_mark png
fi

# freetype ---------------------------------------------------------------
if ! is_done freetype; then
    rm -rf "$BUILD/freetype-2.5.5" && tar -C "$BUILD" -xf "$PROJECT/freetype-2.5.5.tar.bz2"
    cd "$BUILD/freetype-2.5.5"
    ./configure $HOSTOPT --enable-shared --disable-static --without-harfbuzz \
        --without-bzip2 --with-png=yes --with-zlib=yes
    make -j$J && make install || exit 1
    done_mark freetype
fi

# json-c -----------------------------------------------------------------
if ! is_done jsonc; then
    rm -rf "$BUILD/json-c-0.17" "$BUILD/json-c-build" && tar -C "$BUILD" -xf "$SRC/json-c-0.17.tar.gz"
    mkdir -p "$BUILD/json-c-build" && cd "$BUILD/json-c-build"
    cmake ../json-c-0.17 -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=arm \
        -DCMAKE_C_COMPILER="$PATHGCC/$ARMABI-gcc" -DCMAKE_C_FLAGS="$CFLAGS --sysroot=$SYSROOT" \
        -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON \
        -DBUILD_STATIC_LIBS=OFF -DBUILD_TESTING=OFF -DDISABLE_WERROR=ON -DBUILD_APPS=OFF
    make -j$J && make install || exit 1
    done_mark jsonc
fi

# alsa-lib (headers + libasound for linking / packaging) -----------------
if ! is_done alsa; then
    rm -rf "$BUILD/alsa-lib-1.2.9" && tar -C "$BUILD" -xf "$PROJECT/alsa-lib-1.2.9.tar.bz2"
    cd "$BUILD/alsa-lib-1.2.9"
    ./configure $HOSTOPT --enable-shared --disable-static --disable-python \
        --with-configdir=/usr/share/alsa --disable-topology --disable-ucm
    # stage the install: configdir points to the device path, never the host
    rm -rf "$BUILD/alsa-stage"
    make -j$J && make install DESTDIR="$BUILD/alsa-stage" || exit 1
    cp -a "$BUILD/alsa-stage/$DEPS/." "$DEPS/"
    done_mark alsa
fi

# plain SDL 2.0.20 (same version as steward-fu's tree) used only to build
# SDL2_image / SDL2_ttf with matching headers. Not shipped.
if ! is_done sdl2plain; then
    rm -rf "$BUILD/sdl2-plain" && mkdir -p "$BUILD/sdl2-plain"
    cd "$BUILD/sdl2-plain"
    git -C "$NDS" archive HEAD sdl2 | tar -x
    cd sdl2 && rm -rf src/render/nds src/video/nds
    ./autogen.sh >/dev/null
    ./configure $HOSTOPT --disable-video-x11 --disable-video-wayland --disable-video-kmsdrm \
        --disable-video-opengl --disable-video-opengles --disable-video-vulkan \
        --disable-pulseaudio --disable-hidapi --disable-libudev --disable-dbus
    make -j$J && make install || exit 1
    done_mark sdl2plain
fi

# SDL2_image (PNG/BMP only) ----------------------------------------------
if ! is_done sdlimage; then
    rm -rf "$BUILD/SDL2_image-2.8.2" && tar -C "$BUILD" -xf "$SRC/SDL2_image-2.8.2.tar.gz"
    cd "$BUILD/SDL2_image-2.8.2"
    ./configure $HOSTOPT --with-sdl-prefix="$DEPS" --disable-static \
        --disable-avif --disable-jxl --disable-tif --disable-webp --disable-jpg \
        --disable-png-shared --disable-stb-image --enable-png --disable-qoi
    make -j$J && make install || exit 1
    done_mark sdlimage
fi

# SDL2_ttf ---------------------------------------------------------------
if ! is_done sdlttf; then
    rm -rf "$BUILD/SDL2_ttf-2.22.0" && tar -C "$BUILD" -xf "$SRC/SDL2_ttf-2.22.0.tar.gz"
    cd "$BUILD/SDL2_ttf-2.22.0"
    FT2_CONFIG="$DEPS/bin/freetype-config" ./configure $HOSTOPT --with-sdl-prefix="$DEPS" \
        --disable-static --disable-harfbuzz --disable-freetype-builtin
    make -j$J && make install || exit 1
    done_mark sdlttf
fi

# no libtool archives: they make libtool add a host RPATH to our libs
rm -f "$DEPS"/lib/*.la
echo "=== deps ready in $DEPS ==="
