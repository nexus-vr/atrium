# Building Atrium

You get two files: the Ubuntu package and the headset app. The package can
carry the headset app inside, so build the app first.

Everything below runs in a container made from `packaging/Dockerfile`, so
nothing is installed on your own PC. You need Docker, about 15 GB of free disk
space, and patience for gRPC, which is by far the slowest part.

Run the commands from the folder this file is in.

```sh
docker build -t atrium-build packaging
mkdir -p ../work ../out
WORK=$(realpath ../work); OUT=$(realpath ../out)
```

## 1. gRPC 1.49.1

The PC and the headset talk over it. It is needed twice: for the PC and for the
headset's processor.

```sh
git clone --depth 1 -b v1.49.1 --recurse-submodules --shallow-submodules \
  https://github.com/grpc/grpc "$WORK/grpc-src"

docker run --rm -u $(id -u):$(id -g) -v "$WORK":/w atrium-build sh -ec '
  cmake -S /w/grpc-src -B /tmp/n -GNinja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/w/grpc/native -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DgRPC_BUILD_TESTS=OFF -DgRPC_BUILD_CSHARP_EXT=OFF \
    -DCMAKE_CXX_FLAGS="-include cstdint -Wno-missing-template-arg-list-after-template-kw"
  cmake --build /tmp/n; cmake --install /tmp/n'
```

That is enough for the package. If you only want that, go to step 4.

## 2. The Android tools

- **JDK 17**, for example from [Adoptium](https://adoptium.net/).
- **Android SDK**: with Google's
  [command-line tools](https://developer.android.com/studio#command-line-tools-only),
  `sdkmanager "platforms;android-29" "build-tools;30.0.3" "ndk;25.2.9519653" "cmake;3.22.1"`.
- **OpenXR loader 1.0.34**, from Khronos:

```sh
curl -fLo "$WORK/loader.aar" https://repo1.maven.org/maven2/org/khronos/openxr/openxr_loader_for_android/1.0.34/openxr_loader_for_android-1.0.34.aar
for t in Release Debug; do
  d="$WORK/openxr/OpenXR/Libs/Android/arm64-v8a/$t"; mkdir -p "$d"
  unzip -jo "$WORK/loader.aar" prefab/modules/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so -d "$d"
done
```

Say where the first two are:

```sh
SDK=/path/to/android-sdk; JDK=/path/to/jdk-17
```

Then gRPC for the headset:

```sh
docker run --rm -u $(id -u):$(id -g) -v "$WORK":/w -v "$SDK":/sdk:ro atrium-build sh -ec '
  /sdk/cmake/3.22.1/bin/cmake -S /w/grpc-src -B /tmp/a -GNinja -DCMAKE_MAKE_PROGRAM=/usr/bin/ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/w/grpc/android \
    -DCMAKE_TOOLCHAIN_FILE=/sdk/ndk/25.2.9519653/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 \
    -DCMAKE_CXX_FLAGS="-include cstdint -Wno-missing-template-arg-list-after-template-kw" \
    -D_gRPC_CPP_PLUGIN=/w/grpc/native/bin/grpc_cpp_plugin \
    -D_gRPC_PROTOBUF_PROTOC_EXECUTABLE=/w/grpc/native/bin/protoc
  cmake --build /tmp/a; cmake --install /tmp/a'
```

## 3. The headset app

Android only installs signed apps, and only updates an app with one signed by
the same key. Make a key once, and keep it safe and private:

```sh
"$JDK/bin/keytool" -genkeypair -keystore "$HOME/atrium-key.p12" -storetype PKCS12 -alias atrium \
  -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=My Atrium build"
```

```sh
read -rsp "Key password: " ATRIUM_KEY_PASS; export ATRIUM_KEY_PASS
docker run --rm -u $(id -u):$(id -g) -e ATRIUM_KEY_PASS -e HOME=/tmp -e GRADLE_USER_HOME=/w/gradle \
  -e JAVA_HOME=/jdk -e ANDROID_SDK=/sdk -e OPENXR=/w/openxr \
  -e GRPC=/w/grpc/native -e GRPC_ANDROID=/w/grpc/android -e ATRIUM_KEYSTORE=/key.p12 \
  -v "$PWD":/src:ro -v "$WORK":/w -v "$OUT":/out -v "$SDK":/sdk:ro -v "$JDK":/jdk:ro \
  -v "$HOME/atrium-key.p12":/key.p12:ro atrium-build \
  sh -ec 'cp -r /src /tmp/s; bash /tmp/s/packaging/build-headset.sh /out'
```

This downloads Gradle and the OpenXR headers the first time. The result is
`atrium-headset-VERSION.apk`. A headset that has an app from another key must
remove that one first: `atrium-headset remove`.

## 4. The package

```sh
docker run --rm -e GRPC=/w/grpc/native -v "$PWD":/src:ro -v "$WORK":/w -v "$OUT":/out atrium-build \
  sh -ec 'cp -r /src /build-src; bash /build-src/packaging/build.sh /out /out/atrium-headset-*.apk'
```

Leave out the last argument to build it without the headset app. The result is
`atrium_VERSION_amd64.deb`; install it with `sudo apt install ./atrium_*.deb`.

## Without a container

`packaging/build.sh` also runs straight on Ubuntu 26.04 with the packages named
in `packaging/Dockerfile`. It installs into `/opt/atrium` while it builds, so
that folder must be writable, and an installed Atrium would be overwritten.

## Changing things

Most of what you see (bar, panels, lock, notes) is Python in `zen-home`. On an
installed copy those files are in `/opt/atrium/zen-home`; log out and in again
to see a change. The compositor is in `zen`, the headset app in `zen-mirror`.
