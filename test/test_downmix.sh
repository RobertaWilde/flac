#!/bin/sh -e

#  FLAC - Free Lossless Audio Codec
#  Copyright (C) 2026  Xiph.Org Foundation
#
#  This file is part the FLAC project.  FLAC is comprised of several
#  components distributed under different licenses.  The codec libraries
#  are distributed under Xiph.Org's BSD-like license (see the file
#  COPYING.Xiph in this distribution).  All other programs, libraries, and
#  plugins are distributed under the GPL (see COPYING.GPL).  The documentation
#  is distributed under the Gnu FDL (see COPYING.FDL).  Each file in the
#  FLAC distribution contains at the top the terms under which it may be
#  distributed.
#
#  Since this particular file is relevant to all components of FLAC,
#  it may be distributed under the Xiph.Org license, which is the least
#  restrictive of those mentioned above.  See the file COPYING.FDL.

. ./common.sh

PATH="$(pwd)/../src/flac:$PATH"
PATH="$(pwd)/../src/metaflac:$PATH"
PATH="$(pwd)/../objs/$BUILD/bin:$PATH"

run_flac ()
{
	if [ "$FLAC__TEST_WITH_VALGRIND" = yes ] ; then
		echo "valgrind --leak-check=yes --show-reachable=yes --num-callers=50 flac $*" >>test_downmix.valgrind.log
		valgrind --leak-check=yes --show-reachable=yes --num-callers=50 --log-fd=4 flac${EXE} --no-error-on-compression-fail $* 4>>test_downmix.valgrind.log
	else
		flac${EXE} --no-error-on-compression-fail $*
	fi
}

run_metaflac ()
{
	if [ "$FLAC__TEST_WITH_VALGRIND" = yes ] ; then
		echo "valgrind --leak-check=yes --show-reachable=yes --num-callers=50 metaflac $*" >>test_downmix.valgrind.log
		valgrind --leak-check=yes --show-reachable=yes --num-callers=50 --log-fd=4 metaflac${EXE} $* 4>>test_downmix.valgrind.log
	else
		metaflac${EXE} $*
	fi
}

die ()
{
	echo $* 1>&2
	exit 1
}

# number of channels of a WAVE file (bytes 22-23 of the fmt chunk)
wav_channels ()
{
	dd if="$1" bs=1 skip=22 count=2 2>/dev/null | od -An -tu2 | tr -d ' \n'
}

# number of frames of a 16-bit stereo WAVE file with a 16-byte fmt chunk
wav_frames_s16 ()
{
	size=$(dd if="$1" bs=1 skip=40 count=4 2>/dev/null | od -An -tu4 | tr -d ' \n')
	echo $((size / 4))
}

echo "Testing --downmix-stereo ..."

# 6-channel raw input (content is arbitrary noise)
dd if=noise.raw ibs=2 count=132300 of=m6.raw 2>/dev/null || die "ERROR creating m6.raw"
dd if=noise.raw ibs=2 count=44100 of=m1.raw 2>/dev/null || die "ERROR creating m1.raw"
dd if=noise.raw ibs=4 count=44100 of=s2.raw 2>/dev/null || die "ERROR creating s2.raw"

#
# 5.1 -> stereo downmix with loudness compensation
#
run_flac --force --silent --force-raw-format --endian=little --sign=signed --channels=6 --bps=16 --sample-rate=44100 --no-padding -o m6.flac m6.raw || die "ERROR encoding m6"
run_flac --force --silent --decode --downmix-stereo -o m6.out.wav m6.flac 2>downmix.log || die "ERROR decoding m6"
grep -q "downmixing 6 channels (5.1)" downmix.log || die "ERROR: expected 5.1 layout info message"
grep -q "loudness compensation gain" downmix.log || die "ERROR: expected gain info message"
[ "$(wav_channels m6.out.wav)" = 2 ] || die "ERROR: downmixed output is not stereo"
total=$(run_metaflac --show-total-samples m6.flac)
[ "$(wav_frames_s16 m6.out.wav)" = "$total" ] || die "ERROR: downmixed output has wrong number of frames"

#
# edge case: mono input is upmixed to loudness-compensated stereo
#
run_flac --force --silent --force-raw-format --endian=little --sign=signed --channels=1 --bps=16 --sample-rate=44100 --no-padding -o m1.flac m1.raw || die "ERROR encoding m1"
run_flac --force --silent --decode --downmix-stereo -o m1.out.wav m1.flac 2>downmix.log || die "ERROR decoding m1"
grep -q "downmixing 1 channels (mono)" downmix.log || die "ERROR: expected mono layout info message"
[ "$(wav_channels m1.out.wav)" = 2 ] || die "ERROR: mono downmix output is not stereo"
run_flac --force --silent --decode --downmix-stereo --force-raw-format --endian=little --sign=signed -o m1.out.raw m1.flac || die "ERROR decoding m1 to raw"
# both stereo channels must be identical for a mono source
od -An -v -tu2 m1.out.raw | awk '{ for(i=1; i<NF; i+=2) if($i != $(i+1)) bad=1 } END { exit bad }' || die "ERROR: mono downmix channels differ"

#
# stereo input is passed through untouched
#
run_flac --force --silent --force-raw-format --endian=little --sign=signed --channels=2 --bps=16 --sample-rate=44100 --no-padding -o s2.flac s2.raw || die "ERROR encoding s2"
run_flac --force --silent --decode --downmix-stereo --force-raw-format --endian=little --sign=signed -o s2.out.raw s2.flac 2>downmix.log || die "ERROR decoding s2"
grep -q "already stereo" downmix.log || die "ERROR: expected 'already stereo' info message"
cmp s2.raw s2.out.raw || die "ERROR: stereo input was modified by --downmix-stereo"

#
# edge case: missing center channel (6 channels, mask without FC bit)
#
cp m6.flac m6noc.flac
run_metaflac --set-tag="WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x070B" m6noc.flac || die "ERROR setting channel mask tag"
run_flac --force --silent --decode --downmix-stereo -o m6noc.out.wav m6noc.flac 2>downmix.log || die "ERROR decoding m6noc"
grep -q "custom (mask 0x070b)" downmix.log || die "ERROR: expected derived-matrix info message"
[ "$(wav_channels m6noc.out.wav)" = 2 ] || die "ERROR: missing-center downmix output is not stereo"

#
# edge case: all-zero channel weights (LFE-only layout) fall back to equal weights
#
cp m1.flac m1lfe.flac
run_metaflac --set-tag="WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0008" m1lfe.flac || die "ERROR setting channel mask tag"
run_flac --force --silent --decode --downmix-stereo -o m1lfe.out.wav m1lfe.flac 2>downmix.log || die "ERROR decoding m1lfe"
grep -q "weights are all zero, using equal weights" downmix.log || die "ERROR: expected all-zero weights warning"
[ "$(wav_channels m1lfe.out.wav)" = 2 ] || die "ERROR: LFE-only downmix output is not stereo"

#
# edge case: unknown layout falls back to a generic matrix
#
run_flac --force --silent --decode --channel-map=none --downmix-stereo -o m6unk.out.wav m6.flac 2>downmix.log || die "ERROR decoding m6unk"
grep -q "unknown channel layout" downmix.log || die "ERROR: expected unknown layout warning"
[ "$(wav_channels m6unk.out.wav)" = 2 ] || die "ERROR: unknown-layout downmix output is not stereo"

#
# --downmix-stereo is a decoding-only option
#
if run_flac --force --silent --force-raw-format --endian=little --sign=signed --channels=2 --bps=16 --sample-rate=44100 --downmix-stereo -o bad.flac s2.raw 2>/dev/null ; then
	die "ERROR: --downmix-stereo without -d should fail"
fi

rm -f m6.raw m1.raw s2.raw m6.flac m1.flac s2.flac m6noc.flac m1lfe.flac
rm -f m6.out.wav m1.out.wav m1.out.raw s2.out.raw m6noc.out.wav m1lfe.out.wav m6unk.out.wav downmix.log

echo "PASSED: --downmix-stereo tests"
