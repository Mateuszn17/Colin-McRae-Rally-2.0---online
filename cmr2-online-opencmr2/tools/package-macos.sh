#!/bin/bash
# Builds the bridge for macOS (universal: Apple silicon + Intel), runs the
# tests and makes the release package:
#   dist/cmr2online-opencmr2-macos-<version>.zip
#     CMR2 Online for OpenCMR2/
#       Install CMR2 Online.command   (installer / updater / uninstaller)
#       cmr2online-bridge             (the bridge)
#       INSTRUKCJA.txt, INSTRUCTIONS.txt, LICENSE.txt (GPLv3), LICENSE-ENet.txt, SHA256SUMS.txt
#
# Needs: Xcode command line tools, cmake, ninja (brew install cmake ninja).
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="${1:-1.0}"

cmake --preset macos
cmake --build --preset macos
ctest --preset macos

OUT="dist/CMR2 Online for OpenCMR2"
mkdir -p "$OUT"
cp "build/macos/bin/cmr2online-bridge" "$OUT/"
cp "updater/macos/Install CMR2 Online.command" "$OUT/"
cp docs/release/INSTRUKCJA.txt docs/release/INSTRUCTIONS.txt "$OUT/"
cp third_party/cmr2-online-common/third_party/enet/LICENSE "$OUT/LICENSE-ENet.txt"
cp ../LICENSE "$OUT/LICENSE.txt"
chmod 755 "$OUT/cmr2online-bridge" "$OUT/Install CMR2 Online.command"
(cd "$OUT" && shasum -a 256 cmr2online-bridge "Install CMR2 Online.command" > SHA256SUMS.txt)
lipo -info "$OUT/cmr2online-bridge"

ZIP="dist/cmr2online-opencmr2-macos-$VERSION.zip"
rm -f "$ZIP"
ditto -c -k --keepParent "$OUT" "$ZIP"
echo "package: $ZIP"
