#!/usr/bin/env bash
# build-otv.sh — cross-build the OpenTV launcher (otv-launcher) for the MB230.
#
# Builds the launcher + mb230-gateway backends against the VENDOR's Opera
# ffmpeg 4.0 (headers + libs extracted from the firmware /lib/opera) and the
# Mali-G51 EGL/GLES headers/libs. Rebuild after touching open-tv-launcher/*
# or mb230-gateway/*.c.
#
# Prereqs (paths that must exist):
#   /tmp/opencode/vendor-ffmpeg  (include/ + lib/ : ffmpeg 4.0 headers + libs + libmali.so)
#   /tmp/opencode/eglinc         (EGL/ GLES2/ GLES3/ KHR/ headers)
#
#   make -f mb230-gateway/Makefile  DISPLAY=gles2   # default
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FFMPEG="${FFMPEG_DIR:-/tmp/opencode/vendor-ffmpeg}"
EGLINC="${EGLINC_DIR:-/tmp/opencode/eglinc}"
IMAGE="${MB230_DOCKER_IMAGE:-ubuntu:16.04}"

cd "$HERE"

echo "[build-otv] ffmpeg=$FFMPEG egl=$EGLINC"
docker run --rm \
  -v "$HERE":/w \
  -v "$FFMPEG":/ffmpeg \
  -v "$EGLINC":/eglinc \
  -w /w \
  "$IMAGE" \
  sh -c 'apt-get update -qq >/dev/null 2>&1 && \
         apt-get install -y -qq gcc-arm-linux-gnueabihf make >/dev/null 2>&1 && \
         make -C mb230-gateway -f Makefile DISPLAY=gles2'

echo "[build-otv] done:"
ls -la "$HERE/mb230-gateway/otv-launcher"
