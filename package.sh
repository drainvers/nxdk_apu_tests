#!/bin/sh
# Build every test and collect the release files in dist/:
#   apu_loop_<variant>.iso          one disc image per variant, for xemu or
#                                   for burning
#   apu_loop_offset_xbe.zip         xemu361-<variant>/default.xbe folders, to
#                                   copy to a console's hard drive
#   SHA256SUMS
# Usage: ./package.sh   (needs Docker or podman, like each test's build.sh)
set -e
cd "$(dirname "$0")"
root=$PWD

./apu_loop_offset/build.sh

rm -rf dist
mkdir -p dist/stage
for v in control lbo_past_end lbo_ffffff; do
  cp "apu_loop_offset/$v/apu_loop_$v.iso" dist/
  mkdir -p "dist/stage/xemu361-$v"
  cp "apu_loop_offset/$v/bin/default.xbe" "dist/stage/xemu361-$v/"
done
cp LICENSE apu_loop_offset/README.md dist/stage/
(cd dist/stage && python3 -m zipfile -c "$root/dist/apu_loop_offset_xbe.zip" *)
rm -rf dist/stage
(cd dist && sha256sum *.iso *.zip > SHA256SUMS)
ls -l dist
