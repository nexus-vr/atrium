FROM ubuntu:26.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends build-essential clang cmake ninja-build meson pkg-config git ca-certificates curl unzip patch wget \
 libwayland-dev wayland-protocols libwayland-bin libcglm-dev libgbm-dev libglm-dev libglu1-mesa-dev libjpeg-dev librsvg2-dev libdrm-dev libinput-dev libseat-dev libsystemd-dev libxkbcommon-dev libpixman-1-dev libudev-dev libfreetype-dev libfontconfig-dev libdisplay-info-dev libliftoff-dev libegl-dev libgles-dev libgl-dev libvulkan-dev glslang-tools hwdata \
 libxcb1-dev libxcb-composite0-dev libxcb-icccm4-dev libxcb-render0-dev libxcb-res0-dev libxcb-xfixes0-dev libxcb-ewmh-dev libxcb-xinput-dev libxcb-dri3-dev libxcb-present-dev libxcb-shm0-dev libxcb-render-util0-dev libx11-xcb-dev xwayland libcairo2-dev libpng-dev libglib2.0-dev libpango1.0-dev \
 dpkg-dev fakeroot file python3 xxd ripgrep && rm -rf /var/lib/apt/lists/*
