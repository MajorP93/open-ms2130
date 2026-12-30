#!/bin/sh
# SPDX-License-Identifier: MIT
# Unpack a ready-made SDCC into toolchain/ (x86-64 Linux), for systems that only package an older one.
# `make` uses the 4.6.0 from there on its own. Nothing outside this repository is changed; to undo it, delete toolchain/.
# CI installs both of its compilers with this script.
set -eu
version=${1:-4.6.0}     # what releases are built with, also in SDCC_DIR in the Makefile
case $version in
4.5.0) sum=3395722e3f8a31ce6a14c75fc419f586a3573b939f85efee5c88cdd35820a240 ;;
4.6.0) sum=f6b929c62ed3082a26087885e0f1f9bf41878602ef1f57e40b11b4a01bf4f366 ;;
*) echo "usage: $0 [4.5.0|4.6.0]" >&2; exit 2 ;;
esac

if [ "$(uname -s) $(uname -m)" != 'Linux x86_64' ]; then
    echo "$0: this SDCC only runs on x86-64 Linux. README.md (Toolchain) has other ways." >&2
    exit 1
fi
for tool in curl bzip2 sha256sum; do
    command -v "$tool" >/dev/null || { echo "$0: please install $tool first" >&2; exit 1; }
done

cd "$(dirname "$0")/.."
dir=toolchain/sdcc-$version
if [ -e "$dir" ]; then
    echo "$dir is already there"
    exit 0
fi
mkdir -p toolchain
tmp=$(mktemp -d toolchain/tmp.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
curl -fL --retry 3 -o "$tmp/sdcc.tar.bz2" \
    "https://downloads.sourceforge.net/project/sdcc/sdcc-linux-amd64/$version/sdcc-$version-amd64-unknown-linux2.5.tar.bz2"
echo "$sum  $tmp/sdcc.tar.bz2" | sha256sum -c -
tar --no-same-owner -xjf "$tmp/sdcc.tar.bz2" -C "$tmp"
mv "$tmp/sdcc-$version" "$dir"      # last, so a stopped run leaves no half of a compiler
echo "SDCC $version is in $dir"
