#!/bin/sh
# Test scripts/qnx-fill-docs.py with a FAKE capture directory.
#
# Everything happens in a temp dir: the fake capture (every file says
# FAKE-TEST-CAPTURE, numbers are made up) fills a COPY of the docs. The real
# docs are never touched; the filler itself refuses to fill them from a
# capture tagged as a fixture, which this test also checks.
set -eu
cd "$(dirname "$0")/.."
REPO=$(pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
FILL="python3 $REPO/scripts/qnx-fill-docs.py"
fails=0
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

# ---- a copy of the docs --------------------------------------------------------
mkdir -p "$T/root/docs/codelab/assets" "$T/root/docs/devpost" "$T/root/docs/video" "$T/root/docs/media/video"
# the pre-fill docs (the real ones are filled once a real QNX capture exists)
F=tests/fixtures/qnx-fill-docs
cp "$F/CODELAB.md" "$T/root/docs/codelab/"
cp "$F/SUBMISSION.md" "$T/root/docs/devpost/"
cp "$F/SCRIPT.md" "$T/root/docs/video/"
printf '1\n00:00:01,000 --> 00:00:04,000\nOver [N] stalls, worst [max] us.\n' >"$T/root/docs/media/video/voiceover.srt"
before=$($FILL --check --root "$T/root" | tail -1 | cut -d' ' -f1)

# ---- the FAKE capture ----------------------------------------------------------
C=$T/capture
mkdir -p "$C/bench" "$C/notes"
cat >"$C/meta.txt" <<'EOF'
captured_utc=20991231T235900Z
script=tests/test_qnx_fill.sh FAKE-TEST-CAPTURE (not a real QNX run)
uname_s=QNX
uname_r=9.9.9-FAKE
uname_m=x86_64
EOF
for f in uname test_core test_ipc test_kin test_arm test_tel test_integration status stall hog wedge \
         devsentinel minimal; do
    printf '$ fake %s\nFAKE-TEST-CAPTURE output of %s\n' "$f" "$f" >"$C/$f.txt"
    echo "$f 0" >>"$C/MANIFEST"
done
echo "test_ipc 0" >>"$C/MANIFEST"
echo "hog 1" >>"$C/MANIFEST"   # a failed step must be reported
printf '$ mkqnximage --getip\n192.0.2.1 (FAKE-TEST-CAPTURE)\n' >"$C/getip.txt"
printf 'FAKE-TEST-CAPTURE build log\n  LINK build/qnx/bin/sentinel\nexit status: 0\n' >"$C/build-qnx.log"
printf '$ file build/qnx/bin/sentinel\nFAKE-TEST-CAPTURE ELF\n' >"$C/file-sentinel.txt"
cat >"$C/scenarios-summary.txt" <<'EOF'
== Summary: 10 passed, 1 failed, 0 retried (profile strict)
   FAKE-TEST-CAPTURE
EOF
bench() { # FILE LABEL MAX
    cat >"$C/$1" <<EOF
\$ N=7 ./run-bench.sh ./bin
latbench: 7 teleop stalls of 80 ms (label $2)

Sentinel-RT reaction latency  [$2]  7 stalls, 0 missed, 0 resets, 0 commands not acked
  metric (us)                             n        p50        p99        max       mean
  HOLD: detect -> arm ack                 7      111.1      222.2      $3      150.0
  DEGRADED: detect -> arm ack             7      111.1      222.2      333.3      150.0
  HOLD: timer lateness                    7        1.0        2.0        3.0        1.5

  wrote 14 samples to FAKE
EOF
}
bench bench.txt fake 4321.0
bench bench-hog.txt fake+hog 555.5
printf 'label,iter,to,t_fault_ns,t_deadline_ns,t_detect_ns,fault_to_detect_us,timer_late_us,latency_us,ack\n' >"$C/bench/latency-fake.csv"
for i in 0 1 2 3 4 5 6; do echo "fake,$i,HOLD,0,0,0,50000,1.0,$((100 + i * 300)).5,1" >>"$C/bench/latency-fake.csv"; done
echo "FAKE-TEST-CAPTURE: no portability fix needed" >"$C/notes/portability.md"
printf 'FAKE-TEST-CAPTURE not a png\n' >"$C/dashboard-qnx-live.png"

echo "qnx-fill-docs (fake capture, temp copy of the docs)"
# guards
cp -r "$C" "$T/linuxcap"; sed -i 's/uname_s=QNX/uname_s=Linux/' "$T/linuxcap/meta.txt"
check "refuses a non-QNX capture" "! $FILL '$T/linuxcap' --root '$T/root' >/dev/null 2>&1"
check "refuses to fill the real docs from a fixture" "! $FILL '$C' --dry-run >/dev/null 2>&1"
check "--check lists open markers (exit 1)" "! $FILL --check --root '$T/root' >/dev/null"
check "pre-fill docs have open markers with ids" "[ \"$before\" -gt 10 ]"

$FILL "$C" --root "$T/root" >"$T/out.txt"
cat "$T/out.txt" | sed 's/^/       /'
CL=$T/root/docs/codelab/CODELAB.md SU=$T/root/docs/devpost/SUBMISSION.md SC=$T/root/docs/video/SCRIPT.md
for id in codelab-uname codelab-minimal codelab-test-core codelab-test-ipc codelab-status codelab-stall \
          codelab-hog codelab-wedge codelab-devsentinel codelab-bench codelab-scene8 codelab-dashboard \
          codelab-snags codelab-banner; do
    check "$id filled" "! grep -q 'TODO-QNX\[$id\]' '$CL'"
done
for id in submission-numbers submission-accomplish submission-portability submission-evidence \
          submission-status submission-tick-run submission-tick-proof submission-banner; do
    check "$id filled" "! grep -q 'TODO-QNX\[$id\]' '$SU'"
done
check "script-bench-n / -max filled" "grep -q 'Over 7 injected stalls on QNX, the worst reaction was 4,321 microseconds' '$SC'"
check "only the live re-record marker stays" \
    "[ \"\$($FILL --check --root '$T/root' | tail -1)\" = '1 open TODO-QNX marker(s)' ] && grep -q 'TODO-QNX\[script-live\]' '$SC'"
check "a failed target step is reported" "grep -q 'steps that failed on the target: .hog. (exit 1' '$CL' && grep -q 'steps that failed on the target' '$SU'"
check "notes are pasted next to the facts" "grep -q 'FAKE-TEST-CAPTURE: no portability fix needed' '$SU'"
check "every opening marker has its END (or neither)" \
    "[ \$(grep -c 'TODO-QNX\[' '$CL') = \$(grep -c 'END-QNX\[' '$CL') ] && [ \$(grep -c 'TODO-QNX\[' '$SU') = \$(grep -c 'END-QNX\[' '$SU') ]"
check "the host draft banner is gone from the codelab top" "! sed -n 1,12p '$CL' | grep -q 'Draft: host data'"
check "QNX output pasted with its raw-file link" "grep -q 'FAKE-TEST-CAPTURE output of test_ipc' '$CL' && grep -q '(../qnx-run/test_ipc.txt)' '$CL'"
check "a failed scenario is reported, not ticked" "grep -q '10/11 scenarios' '$SU' && grep -q '☐ (QNX run 2099-12-31' '$SU'"
check "a failed claim is reported as not holding" "grep -q 'does not hold' '$CL'"
check "srt numbers filled" "grep -q 'Over 7 stalls, worst 4,321 us' '$T/root/docs/media/video/voiceover.srt'"
check "capture copied to docs/qnx-run" "[ -f '$T/root/docs/qnx-run/test_ipc.txt' ] && [ -f '$T/root/docs/qnx-run/bench/latency-fake.csv' ]"
check "histogram svg written" "grep -q '<svg' '$T/root/docs/codelab/assets/latency-qnx.svg'"
check "second run is a no-op" "cp '$CL' '$T/cl1' && $FILL '$C' --root '$T/root' >/dev/null && cmp -s '$CL' '$T/cl1'"
check "real docs untouched" "git diff --quiet -- docs/qnx-run 2>/dev/null; [ ! -e docs/qnx-run/MANIFEST ] || ! grep -q FAKE docs/qnx-run/meta.txt"

[ "$fails" = 0 ] && echo "test_qnx_fill: all checks passed" || { echo "test_qnx_fill: $fails failed"; exit 1; }
