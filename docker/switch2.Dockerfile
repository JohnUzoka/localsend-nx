# Switch 2 build environment: devkitPro's Switch image with the Switch 2 devkit (libounce, OunceVK's EGL/OpenGL ES,
# libkaihen) from ounce-devkit's install.sh at a pinned commit, plus SDL2 built for it. The Switch 2 devkit has no SDL,
# so SDL2 2.28.5 is built here from libsdl.org's release with devkitPro's Switch patch (the same sources as
# switch-sdl2), pointed at libounce and OunceVK's EGL instead of libnx and Mesa. Libraries that only use the C
# library (SDL2_ttf, freetype, harfbuzz, mbedtls, ...) come unchanged from the Switch 1 portlibs.
FROM docker.io/devkitpro/devkita64:20260219

# ounce-devkit 2026-11-27 ("Update devkitA64 to r30 (GCC 16) in the image").
ARG OUNCE_DEVKIT_COMMIT=707bcc9f2ce4042bd34eff03b6d3f7eb2670aa2b
ARG OUNCE_INSTALL_SHA256=802206c5436ff768344680d119a3e7df2318efcc86680772a98e2f770be8b922

# libounce is built with the devkitA64 devkitPro serves now (r30): programs must be built with at least that one.
RUN dkp-pacman -Sy --noconfirm devkitA64 && \
    /opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc --version | head -n 1

RUN apt-get update && \
    apt-get install -y --no-install-recommends glslang-tools curl ca-certificates && \
    rm -rf /var/lib/apt/lists/*

RUN curl -fsSL -o /tmp/install.sh \
      "https://raw.githubusercontent.com/ouncebrew/ounce-devkit/${OUNCE_DEVKIT_COMMIT}/install.sh" && \
    echo "${OUNCE_INSTALL_SHA256}  /tmp/install.sh" | sha256sum -c - && \
    sh /tmp/install.sh && rm /tmp/install.sh && \
    test -f /opt/devkitpro/libounce/cmake/Switch2.cmake && \
    test -f /opt/devkitpro/portlibs/switch2/lib/libEGL.a && \
    test -f /opt/devkitpro/portlibs/switch/lib/libSDL2_ttf.a

ARG SDL_VERSION=2.28.5
ARG SDL_SHA256=332cb37d0be20cb9541739c61f79bae5a477427d79ae85e352089afdaf6666e4
ARG SDL_PATCH_COMMIT=de1b5b3d5a866709db32a31900e652fba2026f14
ARG SDL_PATCH_SHA256=eb2da665a014dc540ad3dfeb62b3f7c5e15ae090ebdd631fe8b78c1f272c7aa0
RUN cd /tmp && \
    curl -fsSL -o sdl.tar.gz "https://libsdl.org/release/SDL2-${SDL_VERSION}.tar.gz" && \
    echo "${SDL_SHA256}  sdl.tar.gz" | sha256sum -c - && \
    curl -fsSL -o sdl.patch \
      "https://raw.githubusercontent.com/devkitPro/pacman-packages/${SDL_PATCH_COMMIT}/switch/SDL2/SDL2-${SDL_VERSION}.patch" && \
    echo "${SDL_PATCH_SHA256}  sdl.patch" | sha256sum -c - && \
    tar -xzf sdl.tar.gz && cd "SDL2-${SDL_VERSION}" && patch -p1 -i ../sdl.patch && \
    cpu="$(sed -n 's/^SWITCH2_CPU[[:space:]]*:=[[:space:]]*//p' /opt/devkitpro/libounce/switch2_cpu.mk)" && \
    sed -i \
      -e "s|-march=armv8-a+crc+crypto -mtune=cortex-a57|${cpu} -D__SWITCH2__|" \
      -e 's|-isystem ${DEVKITPRO}/libnx/include|-isystem ${DEVKITPRO}/libounce/include -I${DEVKITPRO}/portlibs/switch2/include|' \
      -e 's|-L${DEVKITPRO}/libnx/lib -lEGL -lstdc++ -lglapi -ldrm_nouveau -lnx|-L${DEVKITPRO}/libounce/lib -L${DEVKITPRO}/portlibs/switch2/lib -lEGL -lstdc++ -lnx|' \
      configure && \
    grep -q 'libounce/include' configure && grep -q 'portlibs/switch2/lib -lEGL' configure && \
    . /opt/devkitpro/switch2vars.sh && \
    ./configure --prefix="${PORTLIBS_PREFIX}" --host=aarch64-none-elf --disable-shared --enable-static \
      --enable-audio --enable-joystick --disable-power --disable-filesystem --enable-cpuinfo --enable-pthreads \
      --enable-timers --enable-video >/dev/null && \
    make -j"$(nproc)" >/dev/null && make install >/dev/null && \
    cd / && rm -rf /tmp/sdl* /tmp/SDL2-* && \
    test -f /opt/devkitpro/portlibs/switch2/lib/libSDL2.a
