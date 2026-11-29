# Desktop (Linux) build of LocalSend for Switch, for trying it without a console. mbedtls is built from source at the
# version devkitPro ships for the Switch (2.28), whose API differs from the 3.x in Ubuntu.
FROM ubuntu:26.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config ca-certificates curl libsdl2-dev libsdl2-ttf-dev \
    && rm -rf /var/lib/apt/lists/*
ARG MBEDTLS_VERSION=2.28.10
RUN curl -fsSL "https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v${MBEDTLS_VERSION}.tar.gz" | tar -xz -C /tmp && \
    cmake -S /tmp/mbedtls-${MBEDTLS_VERSION} -B /tmp/mbedtls-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DMBEDTLS_FATAL_WARNINGS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 && \
    ninja -C /tmp/mbedtls-build install && rm -rf /tmp/mbedtls-*
