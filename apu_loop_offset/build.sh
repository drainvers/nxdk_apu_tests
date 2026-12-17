#!/bin/sh
# Build all three test XBEs (and XISOs) with the nxdk Docker image.
# Usage: ./build.sh            (from this directory)
# Output: */bin/default.xbe and */apu_loop_<variant>.iso
set -e
cd "$(dirname "$0")"
docker run --rm -v "$PWD":/work -w /work ghcr.io/xboxdev/nxdk:latest sh -c '
  set -e
  for v in control lbo_past_end lbo_ffffff; do
    echo "=== $v"
    make -C "$v" NXDK_DIR="$NXDK_DIR" -j"$(nproc)"
  done'
