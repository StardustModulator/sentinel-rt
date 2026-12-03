# TITLE: Slow link: +30 ms latency on every teleop cycle for 2 s
# CAPTION: Every operator command arrives 30 ms late: the arm is slowed (DEGRADED), never stopped.
# EXPECT: DEGRADED:teleop_stale (repeatedly, never HOLD or worse) -> RUN after the window
# BOUND: first DEGRADED within 25 ms + 30 ms of added delay; nothing latched
scenario() {
    inject latency 30000 --for 2000
    expect "DEGRADED:teleop_stale<$((TELEOP_WARN_MS + 30))" 1500 --noise teleop_stale
    expect "RUN" 5000 --noise teleop_stale
    settle RUN
}
