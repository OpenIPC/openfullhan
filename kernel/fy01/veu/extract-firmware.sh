#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Take the firmware of FY01's video encoder out of the veu.ko in Molchip's
# MC6630 SDK V1.3.0 (prebuilt/ko). The driver here loads it by the name
# fullhan/fy01-veu.bin:
#
#	./extract-firmware.sh <SDK>/prebuilt/ko/veu.ko fy01-veu.bin
#	install -D -m 644 fy01-veu.bin <root>/lib/firmware/fullhan/fy01-veu.bin

set -e

MODULE_SHA256=78cbe351e9b9d1913b88b839bcd46d9b0be2881916346688ff272e7f196e8f93
OFFSET=217632
SIZE=25868
SHA256=8c58d47f27f2dc844d9f80b96f6c2ce06e8c40793ef58c3e95520c386309a23a

die() { echo "$0: $*" >&2; exit 1; }
sum() { sha256sum < "$1" | cut -d ' ' -f 1; }

[ $# = 2 ] || die "usage: $0 <the SDK's veu.ko> <output file>"
[ -f "$1" ] || die "no file $1"
[ "$(sum "$1")" = $MODULE_SHA256 ] || die "$1 is not the veu.ko of SDK V1.3.0"

tmp=$(mktemp "$2.XXXXXX")
trap 'rm -f "$tmp"' EXIT
tail -c +$((OFFSET + 1)) "$1" | head -c $SIZE > "$tmp"
[ "$(wc -c < "$tmp")" -eq $SIZE ] || die "the firmware has the wrong size"
[ "$(sum "$tmp")" = $SHA256 ] || die "the firmware has the wrong hash"
chmod 644 "$tmp"
mv "$tmp" "$2"
trap - EXIT
echo "$2: $SIZE bytes, sha256 $SHA256"
