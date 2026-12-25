#!/bin/bash
# Builds atrium_VERSION_amd64.deb from this source tree, on Ubuntu 26.04 (or in
# packaging/Dockerfile's container). See BUILDING.md.
#   packaging/build.sh OUTPUT_DIR [HEADSET_APK]
# GRPC: a native Release build of gRPC v1.49.1 (see BUILDING.md), default /grpc
set -euo pipefail
SRC=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(realpath "$1"); APK=${2:-}
VERSION=$(cat "$SRC/VERSION")
GRPC=${GRPC:-/grpc}
P=/opt/atrium
W=${BUILD_DIR:-$(mktemp -d)}; STAGE=$W/stage; ROOT=$STAGE$P
mkdir -p "$W" "$OUT"; rm -rf "$STAGE"
MAP="-ffile-prefix-map=$SRC=. -ffile-prefix-map=$W=build"
export CFLAGS="-O2 $MAP" CXXFLAGS="-O2 $MAP"
export PKG_CONFIG_PATH=$P/lib/pkgconfig:$P/share/pkgconfig
export LD_LIBRARY_PATH=$P/lib
# the parts find each other in /opt/atrium while they build, so this needs to
# be writable: the container is thrown away afterwards
mkdir -p "$P"

meson_part() {  # NAME [OPTIONS]
  local name=$1; shift
  meson setup "$W/$name" "$SRC/$name" --prefix=$P --libdir=lib --buildtype=release -Dwerror=false "$@"
  ninja -C "$W/$name" install
}
meson_part zwin
cmake -S "$SRC/zen-remote" -B "$W/zen-remote" -GNinja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$P \
  -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DZEN_REMOTE_CLIENT=OFF -DCMAKE_PREFIX_PATH="$GRPC" -DZEN_REMOTE_GRPC_SYSROOT="$GRPC" \
  -DZEN_REMOTE_PROTOC_EXECUTABLE="$GRPC/bin/protoc" -DZEN_REMOTE_GRPC_CPP_PLUGIN_EXECUTABLE="$GRPC/bin/grpc_cpp_plugin" ${ZEN_REMOTE_OPTIONS:-}
ninja -C "$W/zen-remote" install
meson_part zukou
meson_part zennist
meson_part zen -Dtests=false
mkdir -p "$W/type"; X=$SRC/zen-home/zen-type/virtual-keyboard-unstable-v1.xml
wayland-scanner client-header "$X" "$W/type/virtual-keyboard-unstable-v1-client-protocol.h"
wayland-scanner private-code "$X" "$W/type/virtual-keyboard-unstable-v1-protocol.c"
cc $CFLAGS -o "$W/zen-type" -I"$W/type" "$SRC/zen-home/zen-type/zen-type.c" "$W/type/virtual-keyboard-unstable-v1-protocol.c" \
  $(pkg-config --cflags --libs wayland-client xkbcommon)

# --- what gets installed
mkdir -p "$ROOT"/{bin,lib,share/atrium/hermes,share/icons,libexec,headset,zennist/environments,theme,tools}
cp $P/bin/{zen-desktop,zennist} "$ROOT/bin/"
cp -a $P/lib/libzukou.so* $P/lib/libzen-remote-server.so* "$ROOT/lib/"
cp -r $P/share/{zen,zennist,backgrounds} "$ROOT/share/"
strip --strip-unneeded "$ROOT"/bin/zen-desktop "$ROOT"/bin/zennist "$ROOT"/lib/*.so*
cp -r "$SRC/zen-home" "$ROOT/"; install -m755 "$W/zen-type" "$ROOT/zen-home/zen-type/zen-type"
rm -f "$ROOT"/zen-home/zen-type/{*.c,*.h,*.xml,build.sh}
cp -r "$SRC/zennist/environments/previews" "$ROOT/zennist/environments/"
cp -r "$SRC"/theme/{gtk,kitty,gtksourceview} "$ROOT/theme/"; cp -r "$SRC/theme/icons/shadcn" "$ROOT/share/icons/"
cp "$SRC/tools/snap.sh" "$ROOT/tools/"
echo "$VERSION" > "$ROOT/VERSION"
mkdir -p "$ROOT/brand/open-ring"; cp "$SRC"/brand/open-ring/{atrium-mark-bar-66.png,atrium-mark.svg,atrium-mark-black.svg} "$ROOT/brand/open-ring/"
cp "$SRC"/packaging/libexec/* "$ROOT/libexec/"; cp "$SRC"/packaging/bin/* "$ROOT/bin/"
cp "$SRC"/packaging/data/{config.toml,atrium.sources,requirements-*.txt} "$ROOT/share/atrium/"; cp "$SRC"/packaging/hermes/* "$ROOT/share/atrium/hermes/"
[ -n "$APK" ] && cp "$APK" "$ROOT/headset/atrium-headset.apk"
for t in zen-agent zen-agent-mcp zen-agentd; do ln -s ../zen-home/agent/$t "$ROOT/bin/$t"; done
ln -s ../zen-home/zen-open/zen-open "$ROOT/bin/zen-open"
find "$ROOT/zen-home" -name '*.md' -prune -o -name __pycache__ -exec rm -rf {} +
mkdir -p "$STAGE"/usr/{bin,share/{xdg-desktop-portal/portals,dbus-1/services,wayland-sessions,applications,doc/atrium,keyrings,fonts/truetype/atrium,icons/hicolor/scalable/apps,icons/hicolor/512x512/apps}} "$STAGE/usr/lib/udev/rules.d"
for t in atrium-setup atrium-check atrium-headset atrium-ai-setup zen-agent zen-agent-mcp zen-open; do ln -s $P/bin/$t "$STAGE/usr/bin/$t"; done
cp "$SRC/packaging/data/atrium.desktop" "$STAGE/usr/share/wayland-sessions/"
cp "$SRC"/zen-home/hermes/dev.atrium.Atrium.desktop "$SRC"/zen-home/notes/dev.atrium.Note.desktop "$STAGE/usr/share/applications/"
cp "$SRC/packaging/data/dev.atrium.Setup.desktop" "$STAGE/usr/share/applications/"
cp "$SRC/packaging/data/dev.atrium.Atrium.svg" "$STAGE/usr/share/icons/hicolor/scalable/apps/"
cp "$SRC/packaging/data/atrium-archive-keyring.gpg" "$STAGE/usr/share/keyrings/"
cp "$SRC/packaging/data/atrium.portal" "$STAGE/usr/share/xdg-desktop-portal/portals/"
cp "$SRC/packaging/data/zen-portals.conf" "$STAGE/usr/share/xdg-desktop-portal/"
cp "$SRC/packaging/data/org.freedesktop.impl.portal.desktop.atrium.service" "$STAGE/usr/share/dbus-1/services/"
cp "$SRC/packaging/data/51-atrium-quest.rules" "$STAGE/usr/lib/udev/rules.d/"
cp "$SRC"/packaging/fonts/*.ttf "$STAGE/usr/share/fonts/truetype/atrium/"
cp "$SRC"/{LICENSE,THIRD-PARTY.md,CHANGELOG.md} "$STAGE/usr/share/doc/atrium/"; cp "$SRC/LICENSE" "$STAGE/usr/share/doc/atrium/copyright"
cp -r "$SRC/licenses" "$STAGE/usr/share/doc/atrium/"

# --- the package
mkdir -p "$W/debian" "$STAGE/DEBIAN"; echo "Source: atrium" > "$W/debian/control"
libs=$(cd "$W" && dpkg-shlibdeps -O --ignore-missing-info -l"$ROOT/lib" "$ROOT"/bin/zen-desktop "$ROOT"/bin/zennist "$ROOT"/lib/*.so "$ROOT"/zen-home/zen-type/zen-type 2>/dev/null | sed 's/^shlibs:Depends=//')
sed -e "s/@VERSION@/$VERSION/" -e "s/@LIBS@/$libs/" -e "s/@SIZE@/$(du -sk "$STAGE" | cut -f1)/" "$SRC/packaging/control.in" > "$STAGE/DEBIAN/control"
install -m755 "$SRC/packaging/postinst" "$SRC/packaging/postrm" "$STAGE/DEBIAN/"
find "$STAGE" -type d -exec chmod 755 {} +; chmod -R go-w "$STAGE"
dpkg-deb --root-owner-group -Zxz --build "$STAGE" "$OUT/atrium_${VERSION}_amd64.deb"
