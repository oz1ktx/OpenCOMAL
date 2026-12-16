#!/usr/bin/env bash
# Assemble CCP.ASM with Digital Research's own ASM.COM, running on cpm-run.
#
#   build_ccp.sh CPM_RUN OUTPUT.BIN
set -eu

CPM_RUN=$(realpath "$1")
OUTPUT=$(realpath -m "$2")
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

cp "$HERE/CCP.ASM" "$HERE/../../tests/cpm/cpm22/ASM.COM" "$WORK"/
cd "$WORK"
"$CPM_RUN" ASM.COM CCP > log.txt
# ASM prints each faulty line with a leading error letter.
if grep -aE '^[A-Z][0-9A-F ]{4} ' log.txt; then
    echo "build_ccp.sh: ASM reported errors" >&2
    exit 1
fi
tr -d '\032' < CCP.HEX > ccp.ihex      # drop CP/M end-of-file padding
objcopy -I ihex -O binary ccp.ihex "$OUTPUT"
