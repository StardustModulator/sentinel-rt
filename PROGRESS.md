# Progress log (Sentinel-RT, QNX Global Hackathon)

Deadline: Dec 15, 2:00 PM EST = Dec 16, 12:30 AM IST. Target submit: Dec 15, 6:00 PM IST.

## State as of Dec 3, 4:00 PM IST
- Repo: https://github.com/StardustModulator/sentinel-rt (PRIVATE; public only with Shiva's OK). Local: /workspace/projects/qnx-sentinel-rt
- main: scaffold (README, PLAN.md, MIT LICENSE). Pushed.
- core-v0 (Claude session #1) finished, verified (make clean && make && make test, demo-host.sh) and merged to main.
  - Prompt: /workspace/projects/qnx-sentinel-rt-prompt.md ; log: /workspace/projects/qnx-sentinel-rt-claude.log
  - Started 2:26 PM IST, timeout 2.5 h. Process: `pgrep -fa "Sentinel-RT in this repo"`.
  - Done so far: common IPC layer (QNX + Linux shim), rule engine + state machine + unit tests, sentinel runtime + UDP telemetry,
    armsim, teleop, faultinj, /dev/sentinel resmgr (+ Linux shim), Makefile, integration test, latency bench, host/viz.
  - Also: qnx/ notes + deploy/run scripts, scripts/demo-host.sh, CI workflow. QNX paths are untested (no qcc yet); see Claude risk notes in README Status.

## Next steps
1. When session #1 ends: verify `make clean && make && make test` and demo-host.sh; push core-v0; merge to main only if green.
2. Blocked on Shiva: myQNX account + free licence + SDP 8.0 install (see PLAN.md / report). Then qcc build + QEMU run.
3. Codelab, dashboard polish, video, Devpost description per PLAN.md day plan.

## Rules
No Devpost/QNX registration or submission by agents. No money. No secrets. Don't touch benchtop-lab*. One Claude session at a time here.

## Known issue (Dec 3, 4:05 PM IST)
- CI: same commit passed on main (run 47080874050) but the demo step flaked on core-v0 (run 47080873975): "2 unexpected results"
  (nofly-zone scenario ended in teleop_stale SAFE_STOP; arm_overruns 10, jitter 2.5 ms on the shared runner). Timing-sensitive
  on non-RT runners. Next Claude session: make the host demo robust on CI (or non-gating), keep unit/integration tests gating.

## Dec 3, 3:35 PM IST: Claude session #2 started (branch `day2`)
- Prompt: /workspace/projects/qnx-sentinel-rt-prompt2.md ; log: /workspace/projects/qnx-sentinel-rt-claude2.log ; timeout 3 h.
- Tasks: CI demo flake (strict default + ci profile), dashboard v1 + athrix polish, QNX 8.0 API review vs official docs,
  non-blocking stop path for a hung armsim, scenarios/ + docs/codelab/OUTLINE.md.
- Palette tokens + OFL fonts copied (read-only) from benchtop-lab docs into host/viz/design/.
- After it ends: verify make/test/demo locally (both profiles), push day2, check CI, ff-merge to main only if green.

## Dec 3, 4:25 PM IST: session #2 checkpoint (still running, not duplicated)
- Item 1 (CI flake): root cause found and fixed in 82715f9. demo-host.sh restarted teleop right after SIGTERM; the new
  instance could lose the race for the channel name (EADDRINUSE) and the link went silent for 1 s -> correct teleop_stale
  SAFE_STOP. faultinj kill now waits for the victim to exit; servers retry channel creation briefly. Unit+integration green.
- Item 4 (non-blocking stop path) committed in 2059e4a (command/ack pulses, ack deadline, escalation). At this commit the demo
  scenario 6 ("controller hang") now escalates to ESTOP instead of the old expected SAFE_STOP: demo 0/5 locally until the
  scenario expectations are updated (Claude is mid-way on that). day2 NOT pushed yet.
- Items 2 (dashboard), 3 (QNX API review), 5 (scenarios + codelab outline): pending in this session.

## Dec 3, 4:50 PM IST: checkpoint
- 4ffe026: scenarios/ (11 scripted fault scenarios, run.sh with sequence assertions, strict|ci timing profiles); demo-host.sh
  is built on it. Strict profile is the default.
- Verified locally from a clean clone: make test all green; demo (strict) 3/3. CI on day2 (run 47093968338): SUCCESS, even with
  the demo still in the strict profile. Item 1 done. day2 pushed (not merged yet).
- Session #2 now on item 3 (QNX API review: sipc_qnx.c, resmgr_qnx.c, Makefile). Item 2 (dashboard) still to do.

## Dec 3, 5:05 PM IST: items 1-2 done (session #2 still finishing)
- Done and committed on day2: 1 CI flake fix (82715f9) + profiles (4ffe026, 6998308); 4 non-blocking pulse stop path with ack
  deadline + escalation (2059e4a); 3 QNX API review (d3a02c0, docs/qnx-api-review.md, `make qnx-check` against stub headers,
  NOT a real qcc build); 2 dashboard v1 on athrix tokens + self-hosted OFL fonts (857b919, docs/media/dashboard.png);
  5 scenarios/ (11) + docs/codelab/OUTLINE.md (9acdf95).
- CI on day2 green: runs 47093968338 and 47096401519. Merged day2 -> main (fast-forward) at this point.
- Remaining for session #2: its own final verification/summary. Dashboard polish pass 2 (video-ready) is the next chunk.

## Dec 3, 5:10 PM IST: b7e83a7 verified and merged to main
- Clean clone of day2@b7e83a7: make test all green; CI green (run 47097273772); main fast-forwarded to b7e83a7.
- Strict demo 2/3 locally: the miss was "ack latency 7.5 ms > 5 ms" while the box was at load avg ~8 (other agents' Claude
  sessions). Strict bounds are meant for QNX / a quiet host; that run is a host-load artefact, not a logic failure. Re-run the strict
  demo on a quiet box before judging.
- Session #2 (pid 1690734) is STILL running (it was never dead); no dashboard-pass-2 session started yet (one session at a time).

## Dec 3, 5:30 PM IST: STOPPED on Claude usage limit
- Session #2 ended on "You've hit your 5-hour limit, resets 7:10pm IST (out of usage credits)". RoboPreflight's session hit the same
  limit (shared account). No new Claude session started; no retries.
- Last green commit: 2601cc4 (strict profile: ack bound 2 ms on QNX, 10 ms non-RT host). Clean clone: all tests pass, strict demo 3/3
  on a quiet box, CI run 47100096426 green. main = day2 = 2601cc4.
- Pending after the limit resets (>= 7:10 PM IST) and only if Benchtop Lab isn't starved: dashboard polish pass 2 (video-ready)
  as ONE session. Check session #2's final summary for anything unfinished before relaunching.

## Dec 3, 7:35 PM IST: polish pass 2 started
- Claude limit reset; main = d618f0d (PROGRESS merged). Session #3 on branch `polish2` (from day2): video-ready dashboard.
- Prompt: /workspace/projects/qnx-sentinel-rt-prompt3.md ; log: /workspace/projects/qnx-sentinel-rt-claude3.log ; claude pid 1918906; cap 2 h.
- Prompt says: on any usage-limit message, commit what's green, write a PARTIAL section here, and stop.

## Dec 3, 7:55 PM IST: polish pass 2 ended early (PARTIAL, NOT a usage limit)
- Cause: the session killed itself. Its cleanup command ran `pgrep -fa "viz.py" | xargs kill`, and the `claude -p` command line
  itself contains "viz.py" (it is in the prompt), so it SIGTERMed its own process (last tool result: exit 137). The "hit your
  5-hour limit" text in its transcript is only a quote of an earlier PROGRESS.md line. No usage-limit error occurred.
  Lesson: never pkill/pgrep -f patterns that appear in the prompt; use pid files.
- Done (uncommitted until now, verified green): backend half of the polish brief. Telemetry platform field (host Linux shim vs
  QNX native, taken from the real build, not hard-coded) + scenario/step annotation marks ("mark" records) emitted by
  scenarios/run.sh, new tests/test_tel.c (8 tests), resmgr presence thread, help text fixes. 
- NOT done: any UI work (host/viz/static untouched): 1080p legibility, QNX evidence strip, scenario captions + bound line,
  motion polish, --demo-replay / ?kiosk=1, new screenshots. docs/media still only has the Dec 3 dashboard.png.
- Verified on this tree: make clean && make && make test all green with -Werror, strict demo 3/3, make qnx-check OK.
- Next: relaunch ONE session for the UI half (prompt3 items 1, 3-7 minus the already-done telemetry), with the no-pkill-f rule.

## Dec 3, 7:58 PM IST: UI polish session started (branch polish3-ui, off main 7d07cec)
- Claude pid 1939809 (timeout wrapper 1939808), prompt /workspace/projects/qnx-sentinel-rt-prompt4.md, log /workspace/projects/qnx-sentinel-rt-claude4.log (empty until it ends; watch `git log polish3-ui`).
- Two accidental duplicate launches (pids 1941054, 1942656) were stopped by recorded PID; only 1939809 runs. Cap 2 h (about 9:55 PM IST).
- Prompt rules: kill by recorded PID only (no pkill -f / pgrep -f / xargs kill on patterns); on a usage-limit message commit green, write PARTIAL here, stop.

## Dec 3, 9:15 PM IST: UI polish (pass 2, UI half) done on polish3-ui (not pushed)
- Commits: 8b100bd (legibility, evidence strip, narration, bound line, motion), fe74f76 (replay/record, kiosk, sample,
  screenshots, tests), 4eba4bf (teardown kills not narrated as faults, README Dashboard section).
- Dashboard: 24-col one-screen layout at 1920x1080, nothing under 13 px, hero state 84 px, tabular Geist Mono numerals.
  Platform strip comes only from telemetry ("host: Linux shim" + "shim-emulated" here; "QNX <release> native" only if the
  sentinel reports qnx-native). Narration from marks (scenario, caption, latest fault); timeline lanes for scenario starts
  and fault flags; latency histogram with the profile bound (pass/fail) + verdict; ghost pose at the stop command and
  distance moved since (dropped when the controller restarts: its home pose isn't motion); reduced-motion respected.
- viz.py: --demo-replay FILE[.gz] (paced, loops, --replay-speed, --replay-at to hold a frame, --replay-list), no UDP in replay,
  SIMULATED REPLAY flag set server-side in the HTML; --record FILE; ?kiosk=1 (server-side; type scales with the window).
- Sample: host/viz/samples/host-scenarios-strict.jsonl.gz, real Linux-host run, 11/11 PASS, 177 KB (README there).
- scenarios/run.sh: teardown/recovery faultinj calls now pass --no-mark (only behaviour change outside host/viz).
- Screenshots (scripts/screenshots.sh, deterministic): docs/media/dashboard.png, dashboard-720p.png, dashboard-light.png,
  state-{run,degraded,hold,safe_stop,estop}.png. Reviewed by eye; fixed clipping, strip overflow, label collisions.
- Tests: viz selftest extended (marks, ghost, bound, replay parsing/pacing/freeze, page flags, sample); new
  tests/test_viz_ui.sh (headless Chrome DOM, 23 checks, skips without Chrome); both in `make test` and CI (new CI step).
- Verified: make clean && make && make test green (-Werror); strict demo 11/11 (twice), ci demo 11/11, make qnx-check OK;
  live mode checked against a real run. One earlier strict demo run had 2 FAILs during a 7.2 s host stall
  (supervisor_loop_gap_max_ms 7185, load avg 6 from another session's pytest, 167 MB free RAM); re-run 11/11.
- Notes: headless Chrome hangs here with --user-data-dir (scripts avoid it). CI has not run on this branch yet (not pushed).
- Next: push polish3-ui, check CI (new Chrome step on ubuntu-latest), merge; re-shoot on QNX once a target run exists.

## Dec 3, 9:25 PM IST: UI polish merged
- PR #2 (polish3-ui) merged to main after CI green (both runs) and local verification: clean clone make test all green (incl. test_viz_ui
  23 checks), strict demo 3/3, qnx-check OK. No usage limit; session ended normally. All branches kept.
- Best screenshots: docs/media/dashboard.png (1920x1080, HOLD) and docs/media/state-estop.png. Host-Linux replay data only (labelled).
- Still open: real QNX build + QEMU run (needs Shiva's myQNX licence + SDP), codelab draft from outline, video script, Devpost text.

## Dec 3, 9:30 PM IST: docs drafts session started (branch docs-drafts, off main e4a5c7b+)
- Claude pid 2049202 (timeout wrapper 2049200); prompt /workspace/projects/qnx-sentinel-rt-prompt5.md; log /workspace/projects/qnx-sentinel-rt-claude5.log; cap 2 h.
- Deliverables: docs/codelab/CODELAB.md, docs/video/SCRIPT.md, docs/devpost/SUBMISSION.md (drafts, host data marked TODO-QNX). Nothing posted.
- Rules: PID-only kills; on a usage-limit message commit green, PARTIAL here, stop. Then PR to main on green CI.

## Dec 3, 9:45 PM IST: docs drafts done (branch docs-drafts, not pushed)
- New: docs/codelab/CODELAB.md (~7.8k words: Step 0 prerequisites from the official QNX Everywhere / QSTI-QEMU / mkqnximage
  pages, Steps 1-8 per OUTLINE.md with real excerpts, commands, expected output, check-yourself + what-just-happened boxes,
  Mermaid diagrams, troubleshooting, animation storyboard); docs/codelab/assets/*.svg (4 hand-made diagrams, rendered and
  checked by eye); docs/codelab/minimal/{watchdog,heartbeat}.c (standalone QNX 8.0 example, added to `make qnx-check`:
  23 files OK; NOT built with qcc). docs/video/SCRIPT.md (2:47, 12 shots, 346 VO words + Shiva's ~20, checklist,
  QNX re-record list, pre-flight, YouTube steps, 15 s fallback). docs/devpost/SUBMISSION.md (all fields, QNX evidence
  table, build/run, bonus pitch, limitations, rules checklist, Shiva actions in IST). README: "Docs" index.
- All host numbers re-captured today: make test green; demo-host.sh strict 11/11 (reaction p50 943.8 / p99 1349.8 us);
  N=200 bench HOLD detect->ack p50 982.3 / p99 1393.6 / max 1539.5 us; with 2 hogs max 6045.9 us; manual stall/estop/wedge logs.
- 27 `<!-- TODO-QNX` markers (codelab 15, submission 8, script 4), each with the visible "Draft: host data" blockquote
  nearby. `git grep -n TODO-QNX` lists them. Internal links/anchors checked (0 broken).
- Official pages that 404'd on Dec 3: qnxeverywhere qdd/getting_started.html and qdd/getting_started_qemu.html. The QSC
  menu names for adding the licence / installing SDP 8.0 are not on the pages read: marked TODO-QNX for the dry run.
- Needs Shiva: myQNX licence + QSC + SDP 8.0 (by Sat Dec 5 IST), keep/drop the AI-assistant sentence in SUBMISSION.md,
  own-voice intro line, repo public + YouTube upload (Dec 14), submit (Dec 15, 6 PM IST).
- Verified at the end: make clean && make && make test green, make qnx-check OK.

## Dec 3, 10:30 PM IST: docs drafts merged (PR #3)
- docs/codelab/CODELAB.md (+ docs/codelab/minimal/ standalone watchdog + 4 SVGs), docs/video/SCRIPT.md (2:47), docs/devpost/SUBMISSION.md. 31 TODO-QNX markers (git grep TODO-QNX).
- CI green, make test green, no usage limit. All data is Linux host; nothing posted. Shiva decisions: keep/drop the Claude Code mention; record own voice; account setup by Dec 5.

## Dec 11, 2026 (IST): finish pass (branch finish-dec11, not pushed)
Done (small commits on finish-dec11; Sylvie pushes / opens the PR):
- **QNX compile-readiness** (docs re-read 2026-12-11, `docs/qnx-api-review.md` "Re-check, 2026-12-11"): stub headers in
  `tools/qnxstub` now put each symbol in the header its lib_ref page names (a missing `#include` fails), with doc-given
  members/values and type-checked `SIGEV_PULSE_*INIT`; `qnx-check` = `-std=c11 -Wall -Wextra -Werror -D_QNX_SOURCE`
  (no `_GNU_SOURCE`), 23 files OK. `TARGET=qnx`: flags/libs cited (`-lsocket` is libsocket.so under io-sock, `-lm`,
  the rest in libc), no `-MMD/-MP` for qcc. `resmgr_qnx.c`: `read64` handler + io_write length check (guide samples).
  Target scripts avoid `dirname` (toybox on QNX). Still NOT a qcc build; nothing has run on QNX.
- **One command for the target run:** `scripts/qnx-deploy.sh` (host: clean `make TARGET=qnx` + codelab minimal, deploy,
  run `scripts/qnx-capture.sh` on the VM as root, fetch to `build/qnx-capture/<stamp>`, live-dashboard screenshot and
  telemetry recording) then `python3 scripts/qnx-fill-docs.py build/qnx-capture/latest`. The filler refuses captures
  whose uname is not QNX and fixtures on the real docs; copies raw files to `docs/qnx-run/`. Tested with a FAKE capture
  on a temp copy of the docs (`tests/test_qnx_fill.sh`, in `make test` and CI) and end to end against a local fake
  target (fake ssh/scp, host binaries; the filler refused the Linux capture as it should).
- **Markers:** every marker is `<!-- TODO-QNX[id] -->...<!-- END-QNX[id] -->`. Resolved now from code/public docs: the
  shot 6-7 deadline check (10 ms ack, 5/25 ms controller on QNX, from src), the QSC menu/host facts (SDP 8.0 does not
  support macOS or ARM hosts), the video-URL spot (now a Shiva comment). Remaining: **25 markers** (`git grep -c
  'TODO-QNX\['`: CODELAB 14, SUBMISSION 8, SCRIPT 3 on 2 lines); 24 are auto-filled by the scripts from a real QNX
  capture, 1 (`script-live`: re-record shots 4-9 on QNX) needs a person.
- **Silent video:** `docs/media/video/sentinel-rt-demo-silent.mp4` (2:47, 1920x1080, 30 fps, H.264 yuv420p, no audio,
  18.6 MB), `voiceover.srt`, `preview.gif`, `poster.png`, README (rebuild with `scripts/make-video.sh`, swap QNX takes,
  one-line ffmpeg voiceover mix). Live shots are Linux-host replay frames labelled "Linux host replay · QNX re-record
  pending"; shot 10 shows host histograms (N=200 today: idle max 907 us, 2 hogs max 5.10 ms) and "QNX 8.0: pending".
  Contact sheet and full-res frames checked by eye. New stills: `docs/media/{devsentinel,sentinelctl-status}-host.png`.
- **Docs:** CODELAB/SUBMISSION snippets checked against src by a review pass (line numbers, host transcript, evidence
  table, stop-before-scenarios fixed); SCRIPT aligned with the cut; README docs index + "QNX run in three commands" +
  current status; **SHIVA-STEPS.md** (steps a-j with times and do-by IST; fallback if no licence).
- Notes: this box has no `make`; checks ran with a locally built GNU make 4.4.1 (`build-tools/minimake.py` lacks
  `$(wildcard)`, so its qnx-check checks 0 files). Machine load from other projects reached ~120 during the session.
Next (Shiva, see SHIVA-STEPS.md): licence + SDP on the x86_64 Ubuntu machine by Sat Dec 12 noon IST, then
`scripts/qnx-deploy.sh`, `scripts/qnx-fill-docs.py`, re-record, voiceover, public repo, YouTube, submit by Tue Dec 15 6 PM IST.

- Dec 11, ~6:05 PM IST (Sylvie review): a leftover video rebuild rewrote docs/media after Claude finished; restored the committed media. The end card showed the placeholder github.com/<owner>/qnx-sentinel-rt: re-rendered only shot 12 with github.com/StardustModulator/sentinel-rt (shots 1-11 bit-identical, PSNR inf), default REPO_URL updated in scripts.

- Dec 12, 2026 (Sylvie): **step f done, 0 open TODO-QNX markers.** Shots 4-9 of the silent cut are now QNX 8.0 footage from one run on the emulated VM (QEMU, no KVM): real terminal output plus the dashboard replaying the telemetry recorded from that run (flag: "REPLAY OF A RECORDED QNX RUN"; platform strip: "QNX 8.0.0 · emulated QEMU, no KVM"). The target now reports an operator label (SRT_VM_LABEL -> telemetry "virt"), so the old "QNX ... native" header text became "QNX <rel> · <label>" when the target says so; unset, it still says native. Shot 10 shows QNX (N=500) beside the Linux host, shot 11 lists the QNX scenario results (10/11 ci, 1/11 strict). Shot 4 voiceover now says "replays telemetry recorded from the target during a live run". Recording: docs/media/video/qnx-live/; rebuild: scripts/make-video-qnx.sh; capture: scripts/video/capture-qnx-live.sh. Same 2:47 timings, so voiceover.srt timing only shifted inside shot 4 and shot 10. The old all-host cut stays in git history.
