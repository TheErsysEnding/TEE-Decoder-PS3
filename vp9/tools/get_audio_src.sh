#!/usr/bin/env bash
# Downloads the audio decoders for the PPU sound test (TEE approved the download on 7 Nov 2026) into their own folders
# in ~/Library/Caches/tee-audio-src and unpacks them there; nothing in them is run, ps3/audio/Makefile compiles them.
#   FAAD2 2.11.2 (AAC, GPL-2.0-or-later)  github.com/knik0/faad2   sha256 3fcbd305e4abd34768c62050e18ca0986f7d9c5eca343fb98275418013065c0e
#   Opus 1.5.2 (BSD-3-Clause)              downloads.xiph.org        sha256 65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1
set -euo pipefail
D="$HOME/Library/Caches/tee-audio-src"
mkdir -p "$D/faad2" "$D/opus"
curl -sL -o "$D/faad2/faad2-2.11.2.tar.gz" https://github.com/knik0/faad2/archive/refs/tags/2.11.2.tar.gz
curl -sL -o "$D/opus/opus-1.5.2.tar.gz" https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz
echo "3fcbd305e4abd34768c62050e18ca0986f7d9c5eca343fb98275418013065c0e  $D/faad2/faad2-2.11.2.tar.gz" | shasum -a 256 -c
echo "65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  $D/opus/opus-1.5.2.tar.gz" | shasum -a 256 -c
tar -xzf "$D/faad2/faad2-2.11.2.tar.gz" -C "$D/faad2"
tar -xzf "$D/opus/opus-1.5.2.tar.gz" -C "$D/opus"
