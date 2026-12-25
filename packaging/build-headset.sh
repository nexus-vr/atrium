#!/bin/bash
# Builds the Quest app from this source tree. See BUILDING.md.
#   packaging/build-headset.sh OUTPUT_DIR
# ANDROID_SDK (platform 29, build-tools 30.0.3, NDK 25.2.9519653, CMake 3.22.1),
# OPENXR (Khronos' OpenXR loader for Android 1.0.34, laid out as BUILDING.md
# says), GRPC (native build: protoc and plugin), GRPC_ANDROID (arm64 build),
# JAVA_HOME (JDK 17). To sign: ATRIUM_KEYSTORE and ATRIUM_KEY_PASS.
set -euo pipefail
SRC=$(cd "$(dirname "$0")/.." && pwd); OUT=$(realpath "$1"); VERSION=$(cat "$SRC/VERSION")
cd "$SRC/zen-mirror"
cat > local.properties <<P
sdk.dir=$ANDROID_SDK
ndk.version=25.2.9519653
ovr_openxr_mobile_sdk.dir=$OPENXR
protoc=$GRPC/bin/protoc
grpc_cpp_plugin=$GRPC/bin/grpc_cpp_plugin
grpc_sysroot=$GRPC_ANDROID
cmake.dir=$ANDROID_SDK/cmake/3.22.1
P
export CXXFLAGS="-ffile-prefix-map=$SRC=." CFLAGS="-ffile-prefix-map=$SRC=."
sh ./gradlew --no-daemon assembleRelease ${ATRIUM_KEYSTORE:+-PatriumKeystore=$ATRIUM_KEYSTORE}
mkdir -p "$OUT"; cp app/build/outputs/apk/release/*.apk "$OUT/atrium-headset-$VERSION.apk"
