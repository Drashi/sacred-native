# Build environment of the PortMaster package (tools/dist/portmaster/make_package.sh): Ubuntu 22.04 on ARM64, so the
# runtime needs glibc 2.35 at most. SDL2 and the GLES/EGL libraries come from the handheld's firmware at run time;
# the image's own (Mesa llvmpipe) only build against them and run the tests.
#   docker build --platform linux/arm64 -t sacred-native-portmaster tools/dist/portmaster
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential g++-12 gcc-12 cmake ninja-build pkg-config git curl ca-certificates xz-utils zip unzip file \
        python3 python3-pip libsdl2-dev libgles-dev libegl-dev libgl-dev zlib1g-dev \
        libgl1-mesa-dri libegl-mesa0 libgles2 libgl1 xvfb xauth fonts-liberation \
    && rm -rf /var/lib/apt/lists/*
# CMake 3.24 or newer (LINK_LIBRARY generator expressions); 22.04 ships 3.22.
RUN pip3 install --no-cache-dir "cmake==3.31.6" "ninja==1.11.1.4"
ENV CC=gcc-12 CXX=g++-12
