# Build native Linux executables and Debian packages against our oldest
# supported Ubuntu/Mint library baseline, including on Fedora Asahi hosts.
FROM docker.io/library/ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential python3 dpkg-dev binutils xz-utils ca-certificates \
        cmake pkg-config libasound2-dev libpulse-dev libudev-dev libdbus-1-dev \
        libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev \
        libxtst-dev libxkbcommon-dev libxrender-dev libwayland-dev wayland-protocols libegl-dev libcurl4-openssl-dev libssl-dev zlib1g-dev libgl-dev libglu1-mesa-dev \
    && rm -rf /var/lib/apt/lists/*

ENV XDG_CACHE_HOME=/tmp/boxedwine-cache
WORKDIR /tmp
