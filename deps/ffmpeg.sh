#!/bin/sh
# FFmpeg's H.264 decoder as static libraries, for src/video.c: libavcodec with that one decoder, and libavutil.
# .github/workflows/build.yml runs this on GitHub's machine, once for the console and once for that machine itself,
# which runs tests/video_test.c, and keeps what it makes in its cache. Nothing of it is ever built on the Mac
# (CLAUDE.md, "The split").
#
#   deps/ffmpeg.sh console <FFmpeg's checkout> <a folder to build in> <where to> <enable|disable>
#   deps/ffmpeg.sh host <FFmpeg's checkout> <a folder to build in> <where to>
#
# It leaves lib/libavcodec.a, lib/libavutil.a and include/ under <where to>, with configure.txt, what configure
# was given and what it answered, config.h, what it found, and licenses/ffmpeg.txt, FFmpeg's licence as it is
# built here. The console's build wants XSDK_HOME, where the toolchain release was unpacked, and takes whether
# FFmpeg's AltiVec code is built. The console's CPU has VMX, but not all of AltiVec: libxenon's patch of GCC
# (toolchain/gcc-9.2.0.diff) turns off the instructions that multiply and add, multiply and sum, multiply every
# other element and sum across (vmladduhm, vmhraddshs, vmsum*, vmule*, vmulo*, vsum*), and xsdk's own compiler
# keeps from them (xsdk:tools/toolchain/build.sh, -fno-tree-vectorize). FFmpeg's AltiVec code is written by hand,
# some of it with those. So the build also leaves vmx.txt, the functions that hold an instruction xsdk's
# tools/xenia_scan.py names, and stack.txt, the functions that take the most stack.
#
# As it is configured here FFmpeg is under the LGPL, version 2.1 or later: no --enable-gpl, no --enable-nonfree and
# no --enable-version3.
set -eu

[ "$#" -ge 4 ] || {
	echo "usage: $0 console|host <FFmpeg's checkout> <a folder to build in> <where to> [enable|disable]" >&2
	exit 2
}
kind=$1
source=$2
build=$3
out=$4
altivec=${5:-enable}

# What both builds are given: the one decoder, with nothing that reads a file, the network or a device, and no
# library the machine happens to have. No threads: FFmpeg then decodes on the thread that calls it, and src/video.c
# keeps two threads from opening a decoder at once, which is all that FFmpeg's own locks would be for here.
COMMON="--disable-everything --enable-decoder=h264
	--disable-programs --disable-doc --disable-checkasm --disable-network --disable-autodetect --disable-iconv
	--disable-avformat --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample
	--disable-pthreads --disable-debug --enable-static --disable-shared"

rm -rf "$build" "$out"
mkdir -p "$build" "$out"
cd "$build"

# Runs configure, keeping what it was given and what it said; a configure that fails shows the end of its own log,
# which has the check that failed and the compiler's words.
configure() {
	{
		echo "configure $*"
		echo
	} > "$out/configure.txt"
	if ! "$source/configure" "$@" >> "$out/configure.txt" 2>&1; then
		cat "$out/configure.txt"
		echo "---- the end of ffbuild/config.log:"
		tail -n 120 ffbuild/config.log || true
		exit 1
	fi
	cat "$out/configure.txt"
}

case "$kind" in
console)
	case "$altivec" in
	enable | disable) ;;
	*)
		echo "$0: AltiVec is to be enable or disable, not '$altivec'" >&2
		exit 2
		;;
	esac
	: "${XSDK_HOME:?XSDK_HOME must say where the toolchain release was unpacked}"
	tools="$XSDK_HOME/xsdk-gcc/bin/powerpc-xsdk-elf-"
	# A title's own flags and its own link (xsdk:cmake/xsdk.cmake): configure's checks each link a program, so what
	# they find is what a title gets of newlib and libxsdk.a. -mcpu=cell is --cpu=cell's. Every function's stack is
	# written beside its object, for the list below.
	# shellcheck disable=SC2086
	configure --prefix="$out" $COMMON \
		--enable-cross-compile --cross-prefix="$tools" --arch=ppc --cpu=cell --target-os=none \
		--"$altivec"-altivec \
		--extra-cflags="-fno-pic -fstack-usage -I$XSDK_HOME/xsdk/include" \
		--extra-ldflags="-static -nostdlib -T $XSDK_HOME/xsdk/src/xsdk.ld" \
		--extra-libs="-Wl,--start-group -lstdc++ $XSDK_HOME/xsdk/build/libxsdk.a -lc -lm -lgcc -Wl,--end-group"
	;;
host)
	# None of FFmpeg's assembly files, which would want nasm installed.
	# shellcheck disable=SC2086
	configure --prefix="$out" $COMMON --disable-x86asm --enable-pic
	;;
*)
	echo "$0: the first argument is console or host, not '$kind'" >&2
	exit 2
	;;
esac

make -j"$(nproc)" > make.log 2>&1 || {
	# The first error and what led to it, then the end.
	awk '/(error|Error)[: ]/ && !hit { hit = NR } { line[NR] = $0 }
		END {
			if (hit) { first = hit > 30 ? hit - 30 : 1; for (i = first; i <= hit + 10 && i <= NR; i++) print line[i] }
			print "---- the end of what make said:"
			first = NR > 40 ? NR - 40 : 1
			for (i = first; i <= NR; i++) print line[i]
		}' make.log
	exit 1
}
make install >> make.log 2>&1 || {
	tail -n 40 make.log
	exit 1
}
# Only the libraries and their headers are wanted, and the licence that goes with them into NOTICES.txt.
rm -rf "$out/lib/pkgconfig" "$out/share"
mkdir -p "$out/licenses"
cp "$source/COPYING.LGPLv2.1" "$out/licenses/ffmpeg.txt"
cp config.h "$out/config.h"
# What configure found that decides how the decoder runs.
grep -E '^#define (ARCH_PPC|ARCH_PPC64|ARCH_X86_64|HAVE_BIGENDIAN|HAVE_ALTIVEC|HAVE_VSX|HAVE_POWER8|HAVE_LDBRX|'\
'HAVE_XFORM_ASM|HAVE_INLINE_ASM|HAVE_THREADS|HAVE_PTHREADS|HAVE_FAST_64BIT|HAVE_FAST_UNALIGNED|'\
'HAVE_POSIX_MEMALIGN|HAVE_MEMALIGN|HAVE_SYSCONF|CONFIG_ERROR_RESILIENCE|CONFIG_SAFE_BITSTREAM_READER|'\
'CONFIG_SMALL|CONFIG_H264_DECODER|CONFIG_H264_PARSER|CONFIG_GPL|CONFIG_NONFREE|CONFIG_VERSION3) ' config.h ||
	true
test -s "$out/lib/libavcodec.a"
test -s "$out/lib/libavutil.a"
test -s "$out/include/libavcodec/avcodec.h"

if [ "$kind" = console ]; then
	# Asked for, AltiVec must have been found: configure only warns when its check of the compiler fails.
	if [ "$altivec" = enable ] && ! grep -q '^#define HAVE_ALTIVEC 1$' config.h; then
		echo "$0: AltiVec was asked for and configure didn't find it" >&2
		exit 1
	fi
	# The functions that take the most stack: a thread has 1 MB, and one that runs out hangs the console.
	find . -name '*.su' -exec cat {} + | sort -u | sort -t "$(printf '\t')" -k2,2nr | awk 'NR <= 12' \
		> "$out/stack.txt" || true
	# The instructions xsdk's own scan of a title names, as ones Xenia skips: by instruction, how many and
	# in how many functions, then the functions.
	"${tools}objdump" -d "$out/lib/libavcodec.a" "$out/lib/libavutil.a" |
		python3 "$XSDK_HOME/xsdk/tools/xenia_scan.py" |
		awk '$1 == "xenia_scan:" && $2 ~ /:$/ && NF >= 4 {
				name = $2; sub(/:$/, "", name)
				count[$4]++
				if (!((name, $4) in seen)) { seen[name, $4] = 1; functions[$4]++ }
				where[name] = where[name] " " $4
				if (!(name in listed)) { listed[name] = 1; order[++names] = name }
			}
			END {
				for (op in count) printf "%s: %d in %d functions\n", op, count[op], functions[op]
				for (i = 1; i <= names; i++) {
					split(where[order[i]], ops, " ")
					delete had
					text = ""
					for (j = 1; j in ops; j++) if (!(ops[j] in had)) { had[ops[j]] = 1; text = text " " ops[j] }
					printf "%s:%s\n", order[i], text
				}
			}' > "$out/vmx.txt" || true
fi

echo "FFmpeg for the $kind:"
ls -l "$out/lib"
