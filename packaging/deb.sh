#!/bin/sh
# Builds a .deb for the Debian or Ubuntu release this runs on, into build-deb/. A package only fits the release it was
# built on, because each one has its own FFmpeg. To build for another, run this inside a container of it.
set -e
cd "$(dirname "$0")/.."
. /etc/os-release
cmake -S . -B build-deb -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DKWOMO_REQUIRE_FFMPEG=ON -DKWOMO_REQUIRE_CURL=ON \
    -DCPACK_DEBIAN_PACKAGE_RELEASE="1~$ID$VERSION_ID"
cmake --build build-deb -j"$(nproc)"
ctest --test-dir build-deb --output-on-failure
(cd build-deb && cpack -G DEB)
# GitHub changes a ~ in the name of a download, so leave it out. The version inside keeps it.
for f in build-deb/*~*.deb; do mv "$f" "$(echo "$f" | sed 's/-1~/_/')"; done
ls build-deb/*.deb
