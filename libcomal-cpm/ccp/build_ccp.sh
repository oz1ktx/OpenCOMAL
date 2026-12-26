#!/usr/bin/env bash
# Assemble CCP.ASM with Digital Research's own ASM.COM, running on cpm-run.
#
#   build_ccp.sh CPM_RUN OUTPUT.BIN [ORIGIN]
#
# ORIGIN (hex, default E800) replaces the address in CCP.ASM. CCP.BIN is
# built for E800 and CCP-E700.BIN for E700: the bytes that differ are the
# high bytes of addresses, which lets the CCP be moved below RSXs.
set -eu

CPM_RUN=$(realpath "$1")
OUTPUT=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

ORIGIN=${3:-E800}
cp "$HERE/../../tests/cpm/cpm22/ASM.COM" "$WORK"/
sed "s/^\torg\t0E800h/\torg\t0${ORIGIN}h/" "$HERE/CCP.ASM" > "$WORK/CCP.ASM"
grep -q "org	0${ORIGIN}h" "$WORK/CCP.ASM" || { echo "build_ccp.sh: no org line in CCP.ASM" >&2; exit 1; }
cd "$WORK"
"$CPM_RUN" ASM.COM CCP > log.txt
# ASM prints each faulty line with a leading error letter.
if grep -aE '^[A-Z][0-9A-F ]{4} ' log.txt; then
    echo "build_ccp.sh: ASM reported errors" >&2
    exit 1
fi
tr -d '\032' < CCP.HEX > ccp.ihex      # drop CP/M end-of-file padding
objcopy -I ihex -O binary ccp.ihex "$OUTPUT"
