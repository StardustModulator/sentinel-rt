# TITLE: Network stall: the teleop link goes silent for 300 ms
# CAPTION: The teleop link goes silent: the sentinel must slow the arm at 25 ms, hold it at 50 ms, then resume by itself.
# EXPECT: DEGRADED:teleop_stale@25 -> HOLD:teleop_stale@50 -> RUN (not latched)
# BOUND: each detection within its deadline after the stall (+ one 5 ms teleop period + profile
# BOUND: tolerance); arm has HOLD in force within SRT_TOL_ACK_US; back to RUN by itself
scenario() {
    inject stall 300
    expect "DEGRADED:teleop_stale@$TELEOP_WARN_MS HOLD:teleop_stale@$TELEOP_HOLD_MS RUN" 3000
    settle RUN
}
