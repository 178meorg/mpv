FROM ubuntu:22.04

ARG DEBIAN_FRONTEND=noninteractive
ARG UBUNTU_MIRROR=mirrors.tuna.tsinghua.edu.cn
ARG PYPI_MIRROR=https://pypi.tuna.tsinghua.edu.cn/simple
# aqt appends /online/qtsdkrepository to this repository root.
ARG QT_REPOSITORY_MIRROR=https://download.qt.io
ARG QT_VERSION=6.11.1
ARG QT_HOST=linux
ARG QT_TARGET=desktop
ARG QT_ARCH=linux_gcc_64
ARG LINUXDEPLOY_URL=https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
ARG LINUXDEPLOY_PLUGIN_QT_URL=https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage
ARG APPIMAGETOOL_URL=https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
ARG MPV_BUILD_MODE=release
ARG MPV_LIBPLACEBO_TRACK=@v7.387.0

ENV QT_ROOT=/opt/Qt/${QT_VERSION}/gcc_64
ENV PATH=/opt/Qt/${QT_VERSION}/gcc_64/bin:${PATH}
ENV CMAKE_PREFIX_PATH=/opt/Qt/${QT_VERSION}/gcc_64
ENV LD_LIBRARY_PATH=/usr/local/lib64:/usr/local/lib:/opt/Qt/${QT_VERSION}/gcc_64/lib
ENV PKG_CONFIG_PATH=/usr/lib64/pkgconfig:/usr/local/.cache/mpv-build/build_libs/lib/pkgconfig:/usr/local/lib64/pkgconfig:/usr/local/lib/pkgconfig:/usr/local/share/pkgconfig
ENV MPV_BUILD_MODE=${MPV_BUILD_MODE}
ENV MPV_LIBPLACEBO_TRACK=${MPV_LIBPLACEBO_TRACK}

RUN sed -i "s|http://archive.ubuntu.com/ubuntu/|http://${UBUNTU_MIRROR}/ubuntu/|g; s|http://security.ubuntu.com/ubuntu/|http://${UBUNTU_MIRROR}/ubuntu/|g" /etc/apt/sources.list \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        gnupg \
        software-properties-common \
    && add-apt-repository -y ppa:savoury1/build-tools \
    && add-apt-repository -y ppa:savoury1/llvm-defaults-13 \
    && add-apt-repository -y ppa:savoury1/graphics \
    && add-apt-repository -y ppa:savoury1/display \
    && add-apt-repository -y ppa:savoury1/multimedia \
    && add-apt-repository -y ppa:kubuntu-ppa/backports-extra \
    && apt-get update \
    && apt-get -y upgrade \
    && apt-get -y dist-upgrade \
    && apt-get install -y --no-install-recommends \
        cmake \
        curl \
        file \
        fuse \
        g++ \
        git \
        autoconf \
        automake \
        glslang-dev \
        ladspa-sdk \
        libasound2-dev \
        libarchive-dev \
        libbluray-dev \
        libbrotli-dev \
        libbs2b-dev \
        libcaca-dev \
        libcdio-paranoia-dev \
        libdav1d-dev \
        libdrm-dev \
        libdvdnav-dev \
        libegl1-mesa-dev \
        libepoxy-dev \
        libfontconfig1 \
        libfontconfig-dev \
        libfribidi-dev \
        libfreetype6-dev \
        libfuse2 \
        libgbm-dev \
        libgl1 \
        libgl1-mesa-dev \
        libgnutls28-dev \
        libharfbuzz-dev \
        libjpeg-dev \
        liblcms2-dev \
        liblua5.2-dev \
        libmodplug-dev \
        libmp3lame-dev \
        libopenal-dev \
        libopencore-amrnb-dev \
        libopencore-amrwb-dev \
        libopus-dev \
        libpipewire-0.3-dev \
        libpulse0 \
        libpulse-dev \
        librtmp-dev \
        librubberband-dev \
        libsixel-dev \
        libsoxr-dev \
        libspeex-dev \
        libssl3 \
        libssh-dev \
        libtool \
        libuchardet-dev \
        libunwind-dev \
        libv4l-dev \
        libva-dev \
        libva-wayland2 \
        libvdpau-dev \
        libvorbis-dev \
        libvo-amrwbenc-dev \
        libvpx-dev \
        libvulkan1 \
        libvulkan-dev \
        libwayland-dev \
        libx11-dev \
        libxext-dev \
        libxcb-cursor0 \
        libxcb-icccm4 \
        libxcb-image0 \
        libxcb-keysyms1 \
        libxcb-render-util0 \
        libxcb-shape0 \
        libxcb-shape0-dev \
        libxcb-xinerama0 \
        libxcb-xkb1 \
        libx264-dev \
        libxkbcommon-x11-0 \
        libxkbcommon-dev \
        libxpresent-dev \
        libxrandr-dev \
        libxss-dev \
        libxv-dev \
        libxvidcore-dev \
        libxml2-dev \
        linux-libc-dev \
        make \
        meson \
        ninja-build \
        nasm \
        python3-docutils \
        patchelf \
        patch \
        pkg-config \
        python3 \
        python3-pip \
        qt6-wayland \
        wayland-protocols \
        x11proto-dev \
        xorg-sgml-doctools \
        xtrans-dev \
        yasm \
        zlib1g-dev \
        zsync \
    && rm -rf /var/lib/apt/lists/*

RUN python3 -m pip install --no-cache-dir \
        --index-url "${PYPI_MIRROR}" \
        --timeout 300 \
        --retries 10 \
        aqtinstall \
    && python3 -m aqt install-qt "${QT_HOST}" "${QT_TARGET}" "${QT_VERSION}" "${QT_ARCH}" \
        -O /opt/Qt \
        -m qtshadertools \
        --base "${QT_REPOSITORY_MIRROR}" \
        --timeout 300 \
    && test -f "/opt/Qt/${QT_VERSION}/gcc_64/lib/cmake/Qt6WaylandClientPrivate/Qt6WaylandClientPrivateConfig.cmake" \
    && test -f "/opt/Qt/${QT_VERSION}/gcc_64/include/QtWaylandClient/${QT_VERSION}/QtWaylandClient/private/qwaylandwindow_p.h" \
    && curl -fsSL "${LINUXDEPLOY_URL}" -o /usr/local/bin/linuxdeploy \
    && curl -fsSL "${LINUXDEPLOY_PLUGIN_QT_URL}" -o /usr/local/bin/linuxdeploy-plugin-qt \
    && curl -fsSL "${APPIMAGETOOL_URL}" -o /usr/local/bin/appimagetool \
    && chmod +x /usr/local/bin/linuxdeploy /usr/local/bin/linuxdeploy-plugin-qt /usr/local/bin/appimagetool

# Keep curl, its shared library and headers on the same Ubuntu security build.
RUN apt-get -o Dir::Etc::sourceparts=- update \
    && apt-get -o Dir::Etc::sourceparts=- install -y --no-install-recommends --allow-downgrades \
        curl/jammy-security libcurl4/jammy-security libcurl4-openssl-dev/jammy-security \
    && rm -rf /var/lib/apt/lists/* \
    && pkg-config --exists libbluray libcurl libxml-2.0

COPY . /usr/local/.cache/mpv-build/
COPY --from=mpv-source / /usr/local/.cache/mpv-build/mpv/
COPY scripts/install-mpv-build.sh /usr/local/bin/install-mpv-build.sh
RUN set -ex; chmod +x /usr/local/bin/install-mpv-build.sh \
    && /usr/local/bin/install-mpv-build.sh \
    && pkg-config --print-errors --exists mpv libavformat libavcodec libavutil libswscale \
    && pkg-config --variable=libdir mpv > /etc/ld.so.conf.d/libmpv.conf \
    && ldconfig \
    && mpv --list-protocols | grep -w bd-webdav

ENV APPIMAGE_EXTRACT_AND_RUN=1
COPY scripts/build-preview-ffmpeg.sh /usr/local/bin/build-preview-ffmpeg.sh
RUN PREVIEW_FFMPEG_WORK_DIR=/usr/local/.cache/lzc-preview-ffmpeg \
    LZC_PREVIEW_FFMPEG_ROOT=/opt/lzc-preview-ffmpeg \
    bash /usr/local/bin/build-preview-ffmpeg.sh
ENV LZC_PREVIEW_FFMPEG_ROOT=/opt/lzc-preview-ffmpeg

WORKDIR /work

ENTRYPOINT ["/bin/bash", "-lc", "if [[ ! -f /src/scripts/package-appimage.sh ]]; then echo 'Missing source mount: bind the repository to /src, for example:' >&2; echo '  docker run --rm -e HOST_UID=\"$(id -u)\" -e HOST_GID=\"$(id -g)\" -v \"$PWD:/src:ro\" -v \"$PWD/dist:/output\" lzc-player-appimage' >&2; exit 64; fi; exec /bin/bash /src/scripts/package-appimage.sh"]
