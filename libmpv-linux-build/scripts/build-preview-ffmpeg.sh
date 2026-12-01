#!/usr/bin/env bash
# Build a private, static Jellyfin FFmpeg SDK for lzc-preview-helper only.
set -Eeuo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION=8.1.3-1
SDK_REVISION="${VERSION}-sdk1"
ARCHIVE_SHA256=87bedcefc860cd234cdeddbebdcd3ce45aeedc81d0fbb258ed839ff778be3140
WORK_DIR="${PREVIEW_FFMPEG_WORK_DIR:-${ROOT_DIR}/.cache/preview-ffmpeg}"
PREFIX="${LZC_PREVIEW_FFMPEG_ROOT:-${WORK_DIR}/install}"
case "$(uname -s)" in MINGW*|MSYS*) PREFIX="$(cygpath -m "${PREFIX}")" ;; esac
JOBS="${PREVIEW_FFMPEG_JOBS:-4}"
for command in curl tar patch make pkg-config cc; do
    command -v "$command" >/dev/null || { echo "Missing command: $command" >&2; exit 1; }
done
pkg-config --exists gnutls dav1d || { echo 'Preview SDK requires GnuTLS and dav1d development packages.' >&2; exit 1; }
if [[ -f "${PREFIX}/lzc-preview-sdk-version" ]] && [[ "$(cat "${PREFIX}/lzc-preview-sdk-version")" == "${SDK_REVISION}" ]]; then
    printf '%s\n' "${PREFIX}"
    exit 0
fi
mkdir -p "${WORK_DIR}" "${PREFIX}"
ARCHIVE="${WORK_DIR}/source.tar.gz"
if [[ ! -f "${ARCHIVE}" ]]; then
    curl -fL --retry 3 "https://codeload.github.com/jellyfin/jellyfin-ffmpeg/tar.gz/refs/tags/v${VERSION}" -o "${ARCHIVE}.download"
    mv "${ARCHIVE}.download" "${ARCHIVE}"
fi
if command -v sha256sum >/dev/null; then
    actual="$(sha256sum "${ARCHIVE}" | cut -d' ' -f1)"
else
    actual="$(shasum -a 256 "${ARCHIVE}" | cut -d' ' -f1)"
fi
[[ "${actual}" == "${ARCHIVE_SHA256}" ]] || { echo 'Preview SDK archive checksum mismatch.' >&2; exit 1; }
SOURCE="${WORK_DIR}/jellyfin-ffmpeg-${VERSION}"
if [[ ! -f "${SOURCE}/.lzc-patched" ]]; then
    # Refuse to patch a partially modified tree after an interrupted build.
    [[ ! -d "${SOURCE}" ]] || { echo "Remove incomplete source tree ${SOURCE} before retrying." >&2; exit 1; }
    tar -xzf "${ARCHIVE}" -C "${WORK_DIR}"
    while IFS= read -r patch_name; do
        [[ -z "${patch_name}" || "${patch_name}" == \#* ]] && continue
        patch -d "${SOURCE}" -p1 --batch < "${SOURCE}/debian/patches/${patch_name}"
    done < "${SOURCE}/debian/patches/series"
    touch "${SOURCE}/.lzc-patched"
fi
mkdir -p "${WORK_DIR}/build"
cd "${WORK_DIR}/build"
# Bash 3.2 (macOS /bin/bash) treats an empty array as unset with `set -u`.
# Keep a required configure flag in the array so it is never empty.
extra=(--enable-pic)
command -v nasm >/dev/null || extra+=(--disable-x86asm)
case "$(uname -s)" in MINGW*|MSYS*) extra+=(--target-os=mingw32) ;; esac
"${SOURCE}/configure" --prefix="${PREFIX}" --libdir="${PREFIX}/lib" \
    --disable-autodetect --disable-shared --enable-static \
    --disable-programs --disable-doc --disable-debug --disable-everything \
    --enable-gnutls --enable-libdav1d \
    --enable-decoder=h264,hevc,libdav1d,vp8,vp9,mpeg4,mpeg2video,vc1,wmv3,mjpeg,prores \
    --enable-demuxer=mov,matroska,avi,mpegts,flv,ogg,asf,mpegps \
    --enable-parser=h264,hevc,av1,vp8,vp9,mpeg4video,mpegvideo,vc1,mjpeg \
    --enable-protocol=file,http,https,tcp,tls,httpproxy,udp \
    --enable-filter=buffer,buffersink,scale,format,tonemapx \
    --enable-avfilter --enable-swscale "${extra[@]}"
make -j"${JOBS}"
make install
mkdir -p "${PREFIX}/share/licenses/lzc-preview-ffmpeg"
cp "${SOURCE}/COPYING.LGPLv2.1" "${SOURCE}/COPYING.LGPLv3" "${SOURCE}/LICENSE.md" "${PREFIX}/share/licenses/lzc-preview-ffmpeg/"
printf 'Jellyfin FFmpeg %s\nSource: https://github.com/jellyfin/jellyfin-ffmpeg/tree/v%s\nArchive SHA256: %s\nBuild recipe: scripts/build-preview-ffmpeg.sh in lzc-player sources\n' \
    "${VERSION}" "${VERSION}" "${ARCHIVE_SHA256}" > "${PREFIX}/share/licenses/lzc-preview-ffmpeg/SOURCE.txt"
printf '%s\n' "${SDK_REVISION}" > "${PREFIX}/lzc-preview-sdk-version"
printf 'Preview FFmpeg SDK: %s\n' "${PREFIX}"
