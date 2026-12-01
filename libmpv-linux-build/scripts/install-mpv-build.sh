#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MPV_BUILD_DIR="${MPV_BUILD_DIR:-${ROOT_DIR}/.cache/mpv-build}"
MPV_BUILD_MODE="${MPV_BUILD_MODE:-release}"
MPV_BUILD_JOBS="${MPV_BUILD_JOBS:-$(nproc)}"
MPV_INSTALL_PREFIX="${MPV_INSTALL_PREFIX:-/usr}"
MPV_BUILD_STATE_DIR="${MPV_BUILD_STATE_DIR:-${MPV_BUILD_DIR}/config}"
export MPV_USE_LOCAL_SOURCE=1

require_command() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "Missing required command: $1" >&2
        exit 1
    fi
}

set_component_track() {
    local component="$1"
    local track="$2"

    case "${track}" in
        master|release)
            ./scripts/switch-branch "${component}" "${track}"
            ;;
        @*)
            mkdir -p "${MPV_BUILD_STATE_DIR}"
            printf '%s\n' "${track}" > "${MPV_BUILD_STATE_DIR}/branch-${component}"
            "./scripts/${component}-clean"
            ;;
        *)
            echo "Unsupported ${component} track: ${track}" >&2
            echo "Use master, release, or @<tag-or-commit>." >&2
            exit 1
            ;;
    esac
}

select_tracks() {
    local ffmpeg_track="${MPV_FFMPEG_TRACK:-${MPV_BUILD_MODE}}"
    local libplacebo_track="${MPV_LIBPLACEBO_TRACK:-${MPV_BUILD_MODE}}"

    if [[ -n "${MPV_LIBASS_TRACK:-}" ]]; then
        echo "MPV_LIBASS_TRACK is not supported by the current upstream mpv-build scripts." >&2
        echo "Leave it unset or vendor your own branch selection logic for libass." >&2
        exit 1
    fi

    set_component_track "ffmpeg" "${ffmpeg_track}"
    set_component_track "libplacebo" "${libplacebo_track}"
}

configure_mpv_options() {
    cat > mpv_options <<EOF
-Dprefix=${MPV_INSTALL_PREFIX}
-Dlibmpv=true
-Dmanpage-build=disabled
-Dopenal=enabled
-Djack=disabled
EOF
}

configure_ffmpeg_options() {
    cat > ffmpeg_options <<'EOF'
--enable-gnutls
--enable-libbluray
--enable-libdav1d
--enable-libmodplug
--enable-libxml2
--enable-libsoxr
--enable-libspeex
--enable-libssh
--enable-libvpx
--enable-libbs2b
--enable-gpl
--enable-libxvid
--enable-libx264
--enable-version3
--enable-libopencore-amrnb
--enable-libopencore-amrwb
--enable-libvo-amrwbenc
EOF
}

patch_jammy_incompatible_dependencies() {
    if [[ -f debian/control ]]; then
        sed -i '/libdisplay-info-dev/d' debian/control
    fi
}

main() {
    require_command git
    require_command meson
    require_command ninja
    require_command pkg-config
    require_command python3

    cd "${MPV_BUILD_DIR}"
    test -f mpv/meson.build
    select_tracks
    ./update --skip-selfupdate
    patch_jammy_incompatible_dependencies
    configure_ffmpeg_options
    configure_mpv_options
    ./build -j"${MPV_BUILD_JOBS}"
    ./install
}

main "$@"
