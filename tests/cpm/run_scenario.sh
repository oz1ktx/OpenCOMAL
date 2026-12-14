#!/usr/bin/env bash
# Run an original CP/M program scenario in a scratch drive folder and check
# what it prints and the files it leaves behind.
#
#   run_scenario.sh CPM_RUN SCENARIO
#
# Scenarios: asm_load, pip_copy, stat_files, ed_insert, bbcbasic_files.
set -u

CPM_RUN=$(realpath "$1")
SCENARIO=$2
FIXTURES=$(cd "$(dirname "$0")" && pwd)
DRIVE=$(mktemp -d)
trap 'rm -rf "$DRIVE"' EXIT

fail() { echo "FAIL ($SCENARIO): $*"; exit 1; }

# run PROGRAM.COM [ARGS...] with console input in $INPUT; output in $OUT
run() {
    OUT=$(cd "$DRIVE" && "$CPM_RUN" -m 100000000 -i "${INPUT:-}" "$@" 2>&1)
    local status=$?
    echo "--- $* ---"
    echo "$OUT"
    [ $status -eq 0 ] || fail "cpm-run $* exited with status $status"
}

expect() { grep -q -- "$1" <<<"$OUT" || fail "expected output matching '$1'"; }

case "$SCENARIO" in
asm_load)
    cp "$FIXTURES"/cpm22/ASM.COM "$FIXTURES"/cpm22/LOAD.COM "$FIXTURES"/HELLO.ASM "$DRIVE"/
    run ASM.COM HELLO
    expect "END OF ASSEMBLY"
    [ -s "$DRIVE/HELLO.HEX" ] || fail "ASM did not write HELLO.HEX"
    [ -s "$DRIVE/HELLO.PRN" ] || fail "ASM did not write HELLO.PRN"
    run LOAD.COM HELLO
    expect "RECORDS WRITTEN"
    run HELLO.COM
    expect "HELLO FROM ASM AND LOAD"
    ;;
pip_copy)
    cp "$FIXTURES"/cpm22/PIP.COM "$FIXTURES"/TEST.TXT "$DRIVE"/
    mkdir "$DRIVE/B"
    run PIP.COM COPY.TXT=TEST.TXT
    run PIP.COM 'B:=*.TXT'
    expect "COPYING"
    for f in "$DRIVE/COPY.TXT" "$DRIVE/B/TEST.TXT" "$DRIVE/B/COPY.TXT"; do
        cmp -s -n 26 "$f" "$FIXTURES/TEST.TXT" || fail "$f is not a copy of TEST.TXT"
    done
    ;;
stat_files)
    cp "$FIXTURES"/cpm22/STAT.COM "$FIXTURES"/TEST.TXT "$DRIVE"/
    run STAT.COM
    expect "A: R/W, Space:"
    run STAT.COM '*.*'
    expect "A:TEST.TXT"
    expect "Bytes Remaining On A:"
    run STAT.COM 'DSK:'
    expect "Kilobyte Drive  Capacity"
    ;;
ed_insert)
    cp "$FIXTURES"/cpm22/ED.COM "$DRIVE"/
    cp "$FIXTURES"/TEST.TXT "$DRIVE"/EDIT.TXT
    INPUT=$'#A\rB\rI\rFIRST LINE\r\x1aE\r' run ED.COM EDIT.TXT
    [ -f "$DRIVE/EDIT.BAK" ] || fail "ED did not keep EDIT.BAK"
    [ "$(head -c 11 "$DRIVE/EDIT.TXT")" = $'FIRST LINE\r' ] || fail "EDIT.TXT does not start with the inserted line"
    grep -q "SECOND LINE" "$DRIVE/EDIT.TXT" || fail "EDIT.TXT lost the original text"
    ;;
bbcbasic_files)
    cp "$FIXTURES"/bbcbasic/BBCBASIC.COM "$DRIVE"/
    INPUT=$'10 PRINT "SAVED PROGRAM"\rSAVE "PROG"\rNEW\rLOAD "PROG"\rRUN\r*DIR *.BBC\r*BYE\r' run BBCBASIC.COM
    expect "SAVED PROGRAM"
    expect "PROG     BBC"
    [ -s "$DRIVE/PROG.BBC" ] || fail "SAVE did not write PROG.BBC"
    ;;
*)
    fail "unknown scenario"
    ;;
esac
echo "PASS ($SCENARIO)"
