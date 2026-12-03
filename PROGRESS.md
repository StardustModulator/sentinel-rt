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
