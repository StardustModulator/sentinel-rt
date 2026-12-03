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
