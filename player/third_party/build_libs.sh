#!/bin/sh
# build_libs.sh [mac|ppu|all] [--clean] - builds the player's two audio libraries out of the source cache, never
# copying their sources into the repository:
#   libopus 1.5.2 (BSD-3-Clause): its decoder - the files TEE's Opus block was verified with (float build,
#     -DVAR_ARRAYS; libopus's own lists celt_sources.mk / silk_sources.mk without the x86 / ARM / MIPS files,
#     src/opus.c, src/opus_decoder.c, src/extensions.c) and the multistream decoder (src/opus_multistream.c,
#     src/opus_multistream_decoder.c) for streams of more than two channels;
#   faad2 2.11.2 (GPL-2.0-or-later): every file of libfaad/, with the defines of its own CMake build.
# Into player/third_party/build/<target>/: lib/libopus.a, lib/libfaad2.a, include/ (opus.h, opus_types.h,
# opus_defines.h, opus_multistream.h, neaacdec.h), obj/, build.log (the compilers' messages) and BUILD-INFO.txt (the
# inputs' versions and sha256, compiler, flags, file lists, the libraries' sha256).
#   mac: the Mac's clang (cc), -O2
#   ppu: ~/ps3dev's ppu-gcc 13 (PSL1GHT), -O2 -mcpu=cell and PSL1GHT's MACHDEP flags - the toolchain TEE's apps run
#        with; the older GCC 7 toolchain in Desktop/CLAUDE-CODE/PS3/ps3dev is refused (mixing the two froze the
#        console once - see hevc/ps3/build.sh)
# The sources: ~/Library/Caches/tee-audio-src (TEE_AUDIO_SRC), fetched once by TEE-VP9-SPU-TEST's
# tools/get_audio_src.sh (TEE approved that download on 2026-11-07): opus/opus-1.5.2(.tar.gz) and
# faad2/faad2-2.11.2(.tar.gz). Before compiling, the tarballs' sha256 and the digest of every .c / .h (/ .mk) file
# of the unpacked folders are compared with the values below (taken 2026-12-02 after `diff -r` of the folders against
# freshly unpacked tarballs); a mismatch stops the build. Incremental (make); prints "LIBS <target> OK" per target.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
SRC=${TEE_AUDIO_SRC:-$HOME/Library/Caches/tee-audio-src}
OPUS=$SRC/opus/opus-1.5.2
FAAD=$SRC/faad2/faad2-2.11.2
OPUS_TGZ=$SRC/opus/opus-1.5.2.tar.gz
FAAD_TGZ=$SRC/faad2/faad2-2.11.2.tar.gz
OPUS_TGZ_SHA=65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1   # downloads.xiph.org
FAAD_TGZ_SHA=3fcbd305e4abd34768c62050e18ca0986f7d9c5eca343fb98275418013065c0e   # github.com/knik0/faad2 tag 2.11.2
OPUS_TREE_SHA=942d53609539cb3d6405cf0e19f3c7ff03892c167773cd56e97f89ead381ab7f  # .c .h .mk files of opus-1.5.2/
FAAD_TREE_SHA=b46333f8f5fda8fc92034ff7d3f5778ca984e7ca0f362ccab0d52494ab05530a  # .c .h files of faad2-2.11.2/
# V0.0.2 - single-file libraries (TEE approved the download on 2026-12-03), each pinned to a commit of its repository:
# minimp3 (CC0), dr_flac (public domain or MIT-0), stb_vorbis and stb_image (public domain or MIT)
MP3_H=$SRC/minimp3/48e3a085f0e1a99446b34614e1e7f17f09dc2e82/minimp3.h        # github.com/lieff/minimp3
FLAC_H=$SRC/dr_libs/dfbebc36e7a17a0f9511798c1bd77d96f0e74413/dr_flac.h       # github.com/mackron/dr_libs
VORBIS_C=$SRC/stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_vorbis.c     # github.com/nothings/stb
IMAGE_H=$SRC/stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image.h       # github.com/nothings/stb (v2.34)
MP3_SHA=eb4b44812cfe77a358aa1820462cc877473a8d97206009ebecd18b60a123875a
FLAC_SHA=bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546
VORBIS_SHA=97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764
IMAGE_SHA=dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020

die() { echo "build_libs.sh: $*" >&2; exit 1; }

what=all
clean=0
for a in "$@"; do
	case "$a" in
	mac|ppu|all) what=$a ;;
	--clean) clean=1 ;;
	*) die "usage: build_libs.sh [mac|ppu|all] [--clean]" ;;
	esac
done

tree_sha() {   # the digest of the listed kinds of files of a folder: sha256 of "sha256  ./path" lines, sorted by path
	(cd "$1" && shift && find . -type f \( "$@" \) | LC_ALL=C sort | xargs shasum -a 256) | shasum -a 256 | cut -c1-64
}

check_sources() {
	[ -d "$OPUS" ] && [ -d "$FAAD" ] || die "no sources in $SRC (TEE-VP9-SPU-TEST/tools/get_audio_src.sh fetches them)"
	for t in "$OPUS_TGZ:$OPUS_TGZ_SHA" "$FAAD_TGZ:$FAAD_TGZ_SHA"; do
		f=${t%%:*}; want=${t##*:}
		[ -f "$f" ] || die "no $f"
		got=$(shasum -a 256 "$f" | cut -c1-64)
		[ "$got" = "$want" ] || die "$f: sha256 $got, expected $want"
	done
	got=$(tree_sha "$OPUS" -name '*.c' -o -name '*.h' -o -name '*.mk')
	[ "$got" = "$OPUS_TREE_SHA" ] || die "$OPUS differs from its tarball (digest $got, expected $OPUS_TREE_SHA)"
	got=$(tree_sha "$FAAD" -name '*.c' -o -name '*.h')
	[ "$got" = "$FAAD_TREE_SHA" ] || die "$FAAD differs from its tarball (digest $got, expected $FAAD_TREE_SHA)"
	for t in "$MP3_H:$MP3_SHA" "$FLAC_H:$FLAC_SHA" "$VORBIS_C:$VORBIS_SHA" "$IMAGE_H:$IMAGE_SHA"; do
		f=${t%%:*}; want=${t##*:}
		[ -f "$f" ] || die "no $f (the single-file libraries, fetched 2026-12-03 with TEE's approval)"
		got=$(shasum -a 256 "$f" | cut -c1-64)
		[ "$got" = "$want" ] || die "$f: sha256 $got, expected $want"
	done
}

# the single-file libraries' configuration - the same macros where they are compiled (gen/tp_*.c) and wherever the
# player includes their headers (include/tp_config.h first): float output, no stdio, no SIMD (the PPU has no SSE /
# NEON and the libraries no AltiVec), only the picture formats the viewer needs
write_singlefile() {
	o=$1
	mkdir -p "$o/gen" "$o/include"
	cat > "$o/include/tp_config.h.new" <<'CFG'
/* tp_config.h - made by player/third_party/build_libs.sh: the single-file libraries' configuration; include it before
   minimp3.h, dr_flac.h, stb_vorbis.c (with STB_VORBIS_HEADER_ONLY) or stb_image.h */
#ifndef TP_CONFIG_H
#define TP_CONFIG_H
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_NO_SIMD
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#define STB_VORBIS_NO_STDIO
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_MAX_DIMENSIONS 16384
#endif
CFG
	cmp -s "$o/include/tp_config.h.new" "$o/include/tp_config.h" && rm -f "$o/include/tp_config.h.new" ||
		mv "$o/include/tp_config.h.new" "$o/include/tp_config.h"
	for pair in "tp_minimp3.c:MINIMP3_IMPLEMENTATION:minimp3.h" "tp_dr_flac.c:DR_FLAC_IMPLEMENTATION:dr_flac.h" \
	            "tp_stb_vorbis.c::stb_vorbis.c" "tp_stb_image.c:STB_IMAGE_IMPLEMENTATION:stb_image.h"; do
		f=${pair%%:*}; rest=${pair#*:}; def=${rest%%:*}; hdr=${rest#*:}
		{ echo "/* $f - made by build_libs.sh: the implementation of $hdr */"; echo '#include "tp_config.h"'
		  [ -n "$def" ] && echo "#define $def"; echo "#include \"$hdr\""; } > "$o/gen/$f.new"
		cmp -s "$o/gen/$f.new" "$o/gen/$f" && rm -f "$o/gen/$f.new" || mv "$o/gen/$f.new" "$o/gen/$f"
	done
	for f in "$MP3_H" "$FLAC_H" "$VORBIS_C" "$IMAGE_H"; do cmp -s "$f" "$o/include/$(basename "$f")" || cp "$f" "$o/include/"; done
}

# libopus's decoder files: its own lists without the architecture-specific ones (as TEE-VP9-SPU-TEST/opus/opus_files.sh)
opus_list() {
	list() { sed -n "/^$2 *=/,/^\$/p" "$OPUS/$1" | grep -o '[a-z_/0-9A-Z]*\.c' | grep -v -e '/x86/' -e '/arm/' -e '/mips/' -e '/tests/'; }
	{ list celt_sources.mk CELT_SOURCES; list silk_sources.mk SILK_SOURCES
	  echo src/opus.c; echo src/opus_decoder.c; echo src/extensions.c
	  echo src/opus_multistream.c; echo src/opus_multistream_decoder.c; } | tr '\n' ' '
}
faad_list() {
	(cd "$FAAD/libfaad" && ls *.c | LC_ALL=C sort | tr '\n' ' ')
}

build_target() {
	t=$1
	out=$here/build/$t
	if [ $clean -eq 1 ]; then rm -rf "$out"; fi
	case "$t" in
	mac)
		CC=cc; AR=ar
		TFLAGS="-O2"
		;;
	ppu)
		PS3DEV=$HOME/ps3dev
		CC=$PS3DEV/ppu/bin/ppu-gcc; AR=$PS3DEV/ppu/bin/ppu-ar
		[ -x "$CC" ] || die "no ppu-gcc in $PS3DEV"
		case "$("$CC" -dumpversion)" in 13.*) ;; *) die "ppu-gcc $("$CC" -dumpversion), expected GCC 13 ($PS3DEV)" ;; esac
		# PSL1GHT's MACHDEP (ppu_rules) and the PPU's CPU
		TFLAGS="-O2 -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections"
		# (V0.0.2, public release) the sources' paths in the program (assert's __FILE__) without the builder's home
		TFLAGS="$TFLAGS -ffile-prefix-map=$HOME/=~/ -ffile-prefix-map=$SRC/=tee-audio-src/ -ffile-prefix-map=$here/=player/third_party/"
		;;
	esac
	mkdir -p "$out/include" "$out/lib"
	write_singlefile "$out"
	OF=$(opus_list); FF=$(faad_list)
	n_o=$(echo $OF | wc -w | tr -d ' '); n_f=$(echo $FF | wc -w | tr -d ' ')
	if ! make -s -j8 -f "$here/libs.mk" OUT="$out" CC="$CC" AR="$AR" TFLAGS="$TFLAGS" OPUS="$OPUS" FAAD="$FAAD" \
	     OPUS_FILES="$OF" FAAD_FILES="$FF" > "$out/build.log.new" 2>&1; then
		cat "$out/build.log.new" >&2
		die "$t: the build failed"
	fi
	# (an up-to-date run compiles nothing: keep the messages of the run that did)
	if [ -s "$out/build.log.new" ] || [ ! -f "$out/build.log" ]; then mv "$out/build.log.new" "$out/build.log"; else rm -f "$out/build.log.new"; fi
	warn=$(grep -c 'warning:' "$out/build.log" || true)
	for h in opus.h opus_types.h opus_defines.h opus_multistream.h; do cp "$OPUS/include/$h" "$out/include/"; done
	cp "$FAAD/include/neaacdec.h" "$out/include/"
	{
		echo "player/third_party/build/$t - made by player/third_party/build_libs.sh"
		echo "inputs:"
		echo "  libopus 1.5.2  $OPUS_TGZ  sha256 $OPUS_TGZ_SHA (BSD-3-Clause)"
		echo "                 tree digest $OPUS_TREE_SHA (.c .h .mk)"
		echo "  faad2 2.11.2   $FAAD_TGZ  sha256 $FAAD_TGZ_SHA (GPL-2.0-or-later)"
		echo "                 tree digest $FAAD_TREE_SHA (.c .h)"
		echo "compiler: $CC ($("$CC" --version 2>&1 | head -1))"
		echo "flags: $TFLAGS"
		echo "libopus defines: -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1"
		echo "faad2 defines: -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DHAVE_STRINGS_H=1 -DHAVE_SYS_STAT_H=1 -DHAVE_SYS_TYPES_H=1 -DPACKAGE_VERSION=\"2.11.2\" -DAPPLY_DRC -DHAVE_LRINTF=1"
		echo "libopus files ($n_o): $OF"
		echo "faad2 files ($n_f, libfaad/): $FF"
		echo "  minimp3        $MP3_H  sha256 $MP3_SHA (CC0)"
		echo "  dr_flac        $FLAC_H  sha256 $FLAC_SHA (public domain / MIT-0)"
		echo "  stb_vorbis     $VORBIS_C  sha256 $VORBIS_SHA (public domain / MIT)"
		echo "  stb_image      $IMAGE_H  sha256 $IMAGE_SHA (public domain / MIT)"
		echo "single-file configuration: include/tp_config.h"
		echo "compiler warnings in build.log: $warn"
		echo "products:"
		(cd "$out" && shasum -a 256 lib/libopus.a lib/libfaad2.a lib/libminimp3.a lib/libdrflac.a lib/libstbvorbis.a lib/libstbimage.a | sed 's/^/  /')
	} > "$out/BUILD-INFO.txt"
	echo "LIBS $t OK ($n_o libopus files, $n_f faad2 files, minimp3 / dr_flac / stb_vorbis / stb_image, $warn compiler warnings; $out)"
}

check_sources
case "$what" in
mac) build_target mac ;;
ppu) build_target ppu ;;
all) build_target mac; build_target ppu ;;
esac
