# Fault scenarios

Named, scripted fault scenarios. The same files run on the Linux host and on the QNX 8.0
target (the runner is POSIX `sh`; QNX's `ksh` runs it unchanged). Each one states its
**expected state sequence** and its **pass/fail bound**, and the runner asserts both.

```sh
scenarios/run.sh                    # all scenarios, strict profile (starts the system itself)
scenarios/run.sh --list             # what each one expects and its bound
scenarios/run.sh 01 06              # a subset
scenarios/run.sh --profile ci       # shared, non-real-time CI runners
./scripts/demo-host.sh              # all of them with the live dashboard (host)
# on the QNX target, from the deployed directory, as root:
./scenarios/run.sh --bin ./bin
```

| # | Scenario | Expected sequence | Bound |
| --- | --- | --- | --- |
| 01 | Network stall (300 ms) | `DEGRADED:teleop_stale@25` → `HOLD:teleop_stale@50` → `RUN` | each detection at its deadline (+5 ms teleop period + tolerance), HOLD in force at the arm |
| 02 | Slow link (+30 ms per cycle, 2 s) | `DEGRADED:teleop_stale` (repeating) → `RUN` | first DEGRADED ≤ 25 + 30 ms; nothing latched |
| 03 | Lossy link (60 % drops, 2 s) | DEGRADED / brief HOLD come and go → `RUN` | never SAFE_STOP or ESTOP |
| 04 | Network stall during the vessel approach | `DEGRADED@25` → `HOLD@50` → `RUN`, then retract | HOLD at the 50 ms deadline while descending |
| 05 | Controller hang (1 kHz loop frozen 400 ms) | `DEGRADED:ctrl_heartbeat` (not applied) → `ESTOP:arm_no_ack`; restart; reset → `HOLD:operator` → `RUN` | ESTOP ≤ ctrl_warn + ack timeout (host 20 + 20 ms, QNX 5 + 10 ms) |
| 06 | Wedged controller (IPC thread busy loop) | `ESTOP:arm_no_ack` (armsim killed, brake line); reset → `RUN` | ESTOP ≤ keepalive + ack timeout (100 + 20 ms host); sentinel answers queries throughout |
| 07 | Controller crash (SIGKILL) | `DEGRADED:ctrl_heartbeat` → `SAFE_STOP:ctrl_heartbeat` (latched across the restart) → reset → `RUN` | SAFE_STOP at the controller deadline (host 150 ms, QNX 25 ms) |
| 08 | Joint-velocity runaway (12 N m bias) | [DEGRADED] → [HOLD] → `ESTOP:joint_velocity` → reset → `RUN` | ESTOP ≤ 500 ms, every command acked |
| 09 | No-fly breach (descent into the vessel margin) | `DEGRADED:nofly_zone` → `HOLD:nofly_zone` (latched) → retract + reset → `RUN` | HOLD before the tip reaches the vessel, acked |
| 10 | CPU hog storm, `SCHED_FIFO` 55 (above armsim, below sentinel) | RT (root/QNX): starved controller → `ESTOP:arm_no_ack`; non-RT host: nothing latched | sentinel query round trip within tolerance during the storm |
| 11 | Operator E-stop via `/dev/sentinel` | `ESTOP:operator` (latched) → reset → `HOLD:operator` → `RUN` | ESTOP in force at the arm within the ack tolerance |

Deadlines used on each platform (the runner passes them to the sentinel and exports them to
the scenarios): teleop 25 / 50 / 1000 ms; controller heartbeat 20 / 150 ms on the Linux host
(no real-time scheduling) and 5 / 25 ms on QNX; command ack 20 ms (host) / 10 ms (QNX);
keepalive 100 ms.

## File format

A scenario is a small shell file: a header the runner prints, and a `scenario()` function
written with a handful of helpers. Helpers stop doing anything after the first failure, so a
scenario body is straight-line code.

```sh
# TITLE: Network stall: the teleop link goes silent for 300 ms
# EXPECT: DEGRADED:teleop_stale@25 -> HOLD:teleop_stale@50 -> RUN (not latched)
# BOUND: each detection within its deadline after the stall (+ tolerance)
scenario() {
    inject stall 300                                   # faultinj stall 300
    expect "DEGRADED:teleop_stale@$TELEOP_WARN_MS HOLD:teleop_stale@$TELEOP_HOLD_MS RUN" 3000
    settle RUN                                         # nothing else happens; ends in RUN
}
```

| Helper | Does |
| --- | --- |
| `inject ARGS…` | `faultinj ARGS…` (stall, latency, drop, path, runaway, freeze, wedge, clear, hog, kill) |
| `expect "SEQ" MS [opts]` | `sentinelctl expect`: the transitions after the last mark/expect must match SEQ within MS |
| `settle STATE [MS] [opts]` | for MS (default 300) nothing but allowed noise happens, and the state is STATE |
| `mark` | new time reference (t0) for the `@`/`<` bounds |
| `operator estop\|reset\|hold` | `echo … > /dev/sentinel` (host: the `sentinel-dev` FIFO); reset retries until accepted |
| `need_state STATE [MS]` | plain wait for a state |
| `restart_armsim`, `show_status KEY…`, `note TEXT` | restart the controller, print status lines, narrate |

The runner marks the time and event cursor right before `scenario()` runs, so the first
`expect` measures from the injection.

### Expected sequences (`sentinelctl expect`)

Tokens, matched in order against the sentinel's transition events:

```
STATE[:cause][?][@MS | <MS][/noack | /anyack]
```

- `STATE`: the state entered (`RUN DEGRADED HOLD SAFE_STOP ESTOP`); `:cause`: the rule
  (`teleop_stale ctrl_heartbeat joint_limit joint_velocity nofly_zone arm_no_ack operator none`).
- `?`: optional step. `@MS`: a deadline. Detected within [MS − 10 − tolerance, MS + tolerance]
  ms of t0, and for heartbeat rules **never early**: the silence measured at detection must be
  at least MS. `<MS`: an upper bound only.
- Acks: by default the arm must have the commanded mode **in force** (its control loop's ack
  pulse, or a newer command's ack), with detect → ack latency within the profile tolerance.
  `/noack` requires that it did *not* ack (crashed, wedged, escalated). `/anyack` skips the check.
- Anything that happens between expected steps is noise. Noise passes only if it is **not
  latched** (below SAFE_STOP) and is a recovery (cause `none`) or has a cause the scenario lists
  with `--noise` (the `ci` profile also tolerates `teleop_stale` and `ctrl_heartbeat`). An
  unexpected SAFE_STOP or ESTOP always fails.

## Timing profiles

`strict` is the default, for local runs and the QNX target. `ci` is for shared non-real-time
runners and must be selected explicitly (`--profile ci` or `SRT_PROFILE=ci`). Both are in
[`profiles/`](profiles/) with their reasoning.

| | strict | ci |
| --- | --- | --- |
| detection slack past a deadline | 15 ms | 250 ms |
| detect → ack (command in force) | ≤ 2 ms on QNX, ≤ 10 ms on the Linux host (measured host p99 ≈ 5 ms) | ≤ 50 ms |
| sentinel query round trip during a check | ≤ 50 ms | ≤ 500 ms |
| transient heartbeat-lateness DEGRADED/HOLD between steps | fails | tolerated |
| failure while the sentinel's own loop stalled > 100 ms (host stall) | fails | INCONCLUSIVE, re-run once |
| sentinel thresholds, expected states/causes, acks, latching | same | same |

A profile never changes the sentinel's configuration or what is asserted; it only widens
latency and deadline bounds of the checker. `test_integration` reads the same `SRT_PROFILE`.

## Why this exists: the CI flake of Dec 3

CI run 47080873975 failed the old demo with "2 unexpected results": the no-fly scenario ended in
`teleop_stale` SAFE_STOP. The cause was not a threshold:

1. **Restart race.** The script restarted teleop right after `faultinj kill teleop --term`.
   SIGTERM is asynchronous, so the new teleop could lose the race for the `teleop` channel
   name, exit with EADDRINUSE, and leave the link silent for 1 s. The sentinel then correctly
   latched SAFE_STOP. Reproduced locally in 2 of 7 runs on two busy CPUs.
2. **Stale-state assertions.** `expect RUN` passed in 0 ms on the state from *before* the
   restart, and a teleop-staleness HOLD could satisfy the no-fly `expect HOLD`. The script never
   checked what actually happened.

Fixes: `faultinj kill` waits until the process is gone and its name is free, servers retry
their channel name while a predecessor exits, scenarios switch trajectories at runtime
(`faultinj path`) instead of restarting teleop, and every step asserts the exact transitions
(state, cause, deadline, ack) after a mark, so a step can't pass on stale state.

Separately, one local run under heavy contention showed the whole host stalling for 5.8 s,
during which no process ran (timer lateness 5.8 s). No software can meet a deadline then. The
sentinel records its own loop gaps, and the `ci` profile reports such a failure as
INCONCLUSIVE and re-runs it, instead of hiding it or counting it as a logic failure.
