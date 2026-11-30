#!/bin/bash
# Builds LocalSend for Switch in Docker, so nothing is installed on this machine.
#   scripts/build.sh switch    -> build_switch/localsend.nro
#   scripts/build.sh switch2   -> build_switch2/localsend-switch2.nro (Switch 2 under kaiHEN; libounce, OunceVK)
#   scripts/build.sh desktop   -> build/localsend (Linux; for trying it without a console)
set -euo pipefail
cd "$(dirname "$0")/.."

case "${1:-switch}" in
    switch)
        docker run --rm -v "$PWD":/work -w /work devkitpro/devkita64 bash -c \
            'cmake -B build_switch -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DCMAKE_BUILD_TYPE=Release >/dev/null && make -C build_switch -j"$(nproc)"'
        ;;
    switch2)
        docker image inspect localsend-nx-switch2 >/dev/null 2>&1 ||
            docker build -t localsend-nx-switch2 -f docker/switch2.Dockerfile docker
        docker run --rm -v "$PWD":/work -w /work localsend-nx-switch2 bash -c \
            'cmake -B build_switch2 -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/libounce/cmake/Switch2.cmake" -DCMAKE_BUILD_TYPE=Release >/dev/null && make -C build_switch2 -j"$(nproc)"'
        # No emulator runs kaiHEN homebrew: check what the files can tell. libounce's OUN0 record after MOD0 (platform 2,
        # version 1; ounce-hbmenu warns about an .nro without it), and nothing from libnx or Switch 1 Mesa linked in.
        python3 - build_switch2/localsend-switch2.nro build_switch2/localsend.map <<'EOF'
import struct, sys
nro = open(sys.argv[1], "rb").read()
mod0 = struct.unpack_from("<I", nro, 4)[0]
at, found = mod0 + 0x1C, None
while at + 12 <= 0x1000 and nro[at:at + 3] in (b"LNY", b"OUN"):
    if nro[at:at + 4] == b"OUN0":
        found = struct.unpack_from("<II", nro, at + 4)
    at += 12
if found != (2, 1):
    sys.exit(f"no OUN0 platform 2 version 1 after MOD0 (found {found})")
link = open(sys.argv[2]).read()
wrong = [lib for lib in ("/opt/devkitpro/libnx/", "portlibs/switch/lib/libEGL", "portlibs/switch/lib/libglapi",
                         "portlibs/switch/lib/libdrm_nouveau", "portlibs/switch/lib/libSDL2.a") if lib in link]
if wrong or "libounce" not in link or "portlibs/switch2/lib/libSDL2.a" not in link:
    sys.exit(f"wrong libraries linked: {wrong or 'libounce or the Switch 2 SDL2 missing'}")
print("switch2 checks: OUN0 platform 2 version 1; libounce, OunceVK EGL and the Switch 2 SDL2 linked, no libnx or Switch 1 Mesa")
EOF
        ;;
    desktop)
        docker image inspect localsend-switch-desktop:sdl >/dev/null 2>&1 ||
            docker build -t localsend-switch-desktop:sdl -f docker/desktop.Dockerfile docker
        docker run --rm -v "$PWD":/work -w /work localsend-switch-desktop:sdl bash -c \
            'cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja -C build'
        ;;
    *)
        echo "usage: $0 [switch|switch2|desktop]" >&2
        exit 1
        ;;
esac
