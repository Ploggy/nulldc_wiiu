# Build environment for nullDC (Wii U).
#
# devkitPro's devkitPPC image already ships the Wii U toolchain (wut, wut-tools, wuhbtool) and cmake/ninja;
# libmocha (FAT32 USB drives) is built from source below, at a pinned commit.
#
# From the repo root:
#   docker build -t nulldc-wiiu wiiu
#   docker run --rm -v "$PWD":/src nulldc-wiiu wiiu/build-wiiu.sh
# devkitPPC image of 2026-10-16, the toolchain v0.800-U1 was built with
FROM devkitpro/devkitppc@sha256:d50f8a886f2ce1d3c22685a774afb0845379876b47d9b41a9b729f4f63a54813

RUN git clone https://github.com/wiiu-env/libmocha.git /tmp/libmocha \
 && cd /tmp/libmocha && git checkout 50fefdf8307a875c63bdbdcf6c973779d4ddac92 && make install && rm -rf /tmp/libmocha

WORKDIR /src
