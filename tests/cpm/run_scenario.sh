#!/usr/bin/env bash
# Run an original CP/M program scenario in a scratch drive folder and check
# what it prints and the files it leaves behind.
#
#   run_scenario.sh CPM_RUN SCENARIO
#
# Scenarios: asm_load, pip_copy, stat_files, ed_insert, bbcbasic_files,
# ccp_builtins, ccp_programs, ccp_submit, ccp_bad_drive, ccp_rebuild,
# cpm3_utilities, cpm3_files, cpm3_rsx.
set -u

CPM_RUN=$(realpath "$1")
SCENARIO=$2
FIXTURES=$(cd "$(dirname "$0")" && pwd)
DRIVE=$(mktemp -d)
trap 'rm -rf "$DRIVE"' EXIT

fail() { echo "FAIL ($SCENARIO): $*"; exit 1; }

# run PROGRAM.COM [ARGS...] with console input in $INPUT and extra cpm-run
# options in $OPTS (such as -3); output in $OUT
run() {
    OUT=$(cd "$DRIVE" && "$CPM_RUN" -m 100000000 ${OPTS:-} -i "${INPUT:-}" "$@" 2>&1)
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
ccp_builtins)
    cp "$FIXTURES"/TEST.TXT "$DRIVE"/
    mkdir "$DRIVE/B"
    INPUT=$'dir\rTYPE TEST.TXT\rREN NEW.TXT=TEST.TXT\rDIR\rSAVE 1 PAGE.BIN\rB:\rDIR\rERA A:NEW.TXT\rNOSUCH\rEXIT\r' run
    expect "A>dir"
    expect "A: TEST     TXT"
    expect "SECOND LINE"
    expect "A: NEW      TXT"
    expect "NO FILE"                # DIR of the empty drive B:
    expect "B>NOSUCH"
    expect "NOSUCH?"
    [ ! -e "$DRIVE/NEW.TXT" ] && [ ! -e "$DRIVE/TEST.TXT" ] || fail "REN or ERA did not work"
    [ "$(stat -c %s "$DRIVE/PAGE.BIN")" = 256 ] || fail "SAVE 1 did not write one page"
    ;;
ccp_programs)
    cp "$FIXTURES"/cpm22/{ASM,LOAD,PIP,STAT}.COM "$FIXTURES"/HELLO.ASM "$FIXTURES"/TEST.TXT "$DRIVE"/
    INPUT=$'ASM HELLO\rLOAD HELLO\rHELLO\rPIP COPY.TXT=TEST.TXT\rSTAT COPY.TXT\rEXIT\r' run
    expect "END OF ASSEMBLY"
    expect "HELLO FROM ASM AND LOAD"
    expect "A:COPY.TXT"
    cmp -s -n 26 "$DRIVE/COPY.TXT" "$FIXTURES/TEST.TXT" || fail "PIP did not copy TEST.TXT"
    ;;
ccp_submit)
    cp "$FIXTURES"/cpm22/{SUBMIT,PIP}.COM "$FIXTURES"/TEST.TXT "$DRIVE"/
    printf 'PIP $1=TEST.TXT\r\nDIR $1\r\nERA TEST.TXT\r\n\x1a' > "$DRIVE/JOB.SUB"
    INPUT=$'SUBMIT JOB OUT.TXT\rEXIT\r' run
    expect "A>PIP OUT.TXT=TEST.TXT"
    expect "A: OUT      TXT"
    [ -s "$DRIVE/OUT.TXT" ] && [ ! -e "$DRIVE/TEST.TXT" ] || fail "SUBMIT did not run all lines"
    [ "$(grep -c 'A>DIR OUT' <<<"$OUT")" = 1 ] || fail "SUBMIT repeated a line"
    [ ! -e "$DRIVE/\$\$\$.SUB" ] || fail "\$\$\$.SUB was left behind"
    ;;
ccp_bad_drive)
    cp "$FIXTURES"/TEST.TXT "$DRIVE"/
    INPUT=$'ERA C:*.TXT\r C:\r DIR\rEXIT\r' run
    expect "Bdos Err On C: Select"
    [ -e "$DRIVE/TEST.TXT" ] || fail "ERA on a missing drive erased a file on A:"
    expect "A: TEST     TXT"
    ;;
cpm3_utilities)
    # Digital Research's CP/M 3 utilities, with BDOS 12 reporting 3.1 (-3).
    cp "$FIXTURES"/cpm3/*.COM "$FIXTURES"/cpm3/HELP.HLP "$FIXTURES"/TEST.TXT "$DRIVE"/
    OPTS=-3
    run DATE.COM
    expect "$(date +%m/%d/%Y)"
    run DIR.COM '*.TXT [FULL]'
    expect "TEST     TXT     2k      1 Dir RW"
    expect "Total Records =       1"
    run SHOW.COM
    expect "A: RW, Space:"
    run TYPE.COM TEST.TXT
    expect "HELLO CP/M"
    INPUT=$'\r' run HELP.COM DATE
    expect "The DATE command lets you display and set the date"
    # SETDEF changes the date format in the SCB, which DATE reads in the same session.
    INPUT=$'SETDEF [UK]\rDATE\rEXIT\r' run
    expect "Date format used     - UK"
    expect "$(date +%d/%m/%Y)"
    ;;
cpm3_files)
    cp "$FIXTURES"/cpm3/PIP.COM "$FIXTURES"/cpm3/RENAME.COM "$FIXTURES"/cpm3/ERASE.COM \
       "$FIXTURES"/cpm3/ED.COM "$FIXTURES"/TEST.TXT "$DRIVE"/
    OPTS=-3
    run PIP.COM COPY.TXT=TEST.TXT
    cmp -s -n 26 "$DRIVE/COPY.TXT" "$FIXTURES/TEST.TXT" || fail "PIP did not copy TEST.TXT"
    run RENAME.COM NEW.TXT=COPY.TXT
    [ -e "$DRIVE/NEW.TXT" ] && [ ! -e "$DRIVE/COPY.TXT" ] || fail "RENAME did not rename COPY.TXT"
    # ERASE puts its search back through the SCB after each file it deletes.
    cp "$DRIVE/NEW.TXT" "$DRIVE/NEW2.TXT"
    run ERASE.COM 'NEW*.TXT'
    [ ! -e "$DRIVE/NEW.TXT" ] && [ ! -e "$DRIVE/NEW2.TXT" ] || fail "ERASE did not erase NEW*.TXT"
    INPUT=$'#a\ri\rADDED LINE\r\x1a\re\r' run ED.COM TEST.TXT
    head -1 "$DRIVE/TEST.TXT" | grep -q "^ADDED LINE" || fail "ED did not insert the line"
    [ -e "$DRIVE/TEST.BAK" ] || fail "ED did not keep TEST.BAK"
    ;;
cpm3_rsx)
    # Programs that carry an RSX. At the prompt the RSX stays below the BDOS
    # and the CCP is moved below it, so the RSX sees the CCP's calls.
    for f in SUBMIT GET PUT SAVE SET ED DUMP TYPE; do cp "$FIXTURES/cpm3/$f.COM" "$DRIVE"/; done
    cp "$FIXTURES"/TEST.TXT "$DRIVE"/
    OPTS=-3
    printf 'A:TYPE TEST.TXT\r\n' > "$DRIVE/JOB.SUB"
    INPUT=$'SUBMIT JOB\r' run
    expect "A>A:TYPE TEST.TXT"
    expect "SECOND LINE"
    INPUT=$'PUT CONSOLE OUTPUT TO FILE OUT.TXT\rA:TYPE TEST.TXT\r' run
    expect "Putting console output to file: OUT.TXT"
    grep -q "SECOND LINE" "$DRIVE/OUT.TXT" || fail "PUT did not write the output to OUT.TXT"
    printf '#a\r\n#t\r\ne\r\n' > "$DRIVE/EDCMDS.TXT"
    INPUT=$'GET CONSOLE INPUT FROM FILE EDCMDS.TXT\rED TEST.TXT\r' run
    expect "Getting console input from file: EDCMDS.TXT"
    expect "1: \*#t"
    [ -e "$DRIVE/EDCMDS.TXT" ] || fail "GET deleted its input file"
    # SAVE's RSX catches the next program's warm boot (A:SAVE: SAVE is also a CCP command).
    INPUT=$'A:SAVE\rA:DUMP TEST.TXT\rSAVED.COM\r100\r1FF\r' run
    expect "CP/M 3 SAVE"
    cmp -s -n 256 "$DRIVE/SAVED.COM" "$DRIVE/DUMP.COM" || fail "SAVE did not save DUMP.COM's first page"
    run SET.COM 'TEST.TXT [RO]'
    expect "set to directory (DIR), Read Only (RO)"
    ;;
ccp_rebuild)
    CCP=$FIXTURES/../../libcomal-cpm/ccp
    bash "$CCP/build_ccp.sh" "$CPM_RUN" "$DRIVE/CCP.BIN" || fail "CCP.ASM does not assemble"
    cmp "$DRIVE/CCP.BIN" "$CCP/CCP.BIN" || fail "CCP.BIN does not match CCP.ASM"
    bash "$CCP/build_ccp.sh" "$CPM_RUN" "$DRIVE/CCP-E700.BIN" E700 || fail "CCP.ASM does not assemble at E700h"
    cmp "$DRIVE/CCP-E700.BIN" "$CCP/CCP-E700.BIN" || fail "CCP-E700.BIN does not match CCP.ASM"
    ;;
*)
    fail "unknown scenario"
    ;;
esac
echo "PASS ($SCENARIO)"
