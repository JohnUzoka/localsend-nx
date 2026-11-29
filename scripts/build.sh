#!/bin/bash
# Builds LocalSend for Switch in Docker, so nothing is installed on this machine.
#   scripts/build.sh switch    -> build_switch/localsend.nro
#   scripts/build.sh desktop   -> build/localsend (Linux; for trying it without a console)
set -euo pipefail
cd "$(dirname "$0")/.."

case "${1:-switch}" in
    switch)
        docker run --rm -v "$PWD":/work -w /work devkitpro/devkita64 bash -c \
            'cmake -B build_switch -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DCMAKE_BUILD_TYPE=Release >/dev/null && make -C build_switch -j"$(nproc)"'
        ;;
    desktop)
        docker image inspect localsend-switch-desktop:sdl >/dev/null 2>&1 ||
            docker build -t localsend-switch-desktop:sdl -f docker/desktop.Dockerfile docker
        docker run --rm -v "$PWD":/work -w /work localsend-switch-desktop:sdl bash -c \
            'cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja -C build'
        ;;
    *)
        echo "usage: $0 [switch|desktop]" >&2
        exit 1
        ;;
esac
