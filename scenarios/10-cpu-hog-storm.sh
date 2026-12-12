# TITLE: CPU hog storm at high priority (SCHED_FIFO 55: above armsim, below the sentinel)
# CAPTION: CPU hog threads flood the machine: the supervisor must stay on time.
# EXPECT: with RT priorities (QNX, root): the starved controller misses its deadline ->
# EXPECT: ESTOP (arm_no_ack or ctrl_heartbeat path) while the sentinel stays on time ; recover.
# EXPECT: without RT (non-root Linux): no latched state; transient heartbeat DEGRADED/HOLD only
# (The optional DEGRADED / SAFE_STOP steps are /anyack: the controller is the
# thread being starved, so it may not ack them; seen on the first QNX run.)
# BOUND: sentinel query round trip <= SRT_TOL_RTT_MS during the storm; no unexpected latch
scenario() {
    if [ "$RT" = 1 ]; then
        inject hog --threads "$NCPU" --prio 55 --for 1500
        expect "DEGRADED?/anyack SAFE_STOP:ctrl_heartbeat?/anyack ESTOP:arm_no_ack/noack" 3000 --noise teleop_stale,ctrl_heartbeat
        restart_armsim
        operator reset
        expect "HOLD:operator RUN" 3000 --noise teleop_stale,ctrl_heartbeat
    else
        step "No SCHED_FIFO on this host: $NCPU busy threads at normal priority for 1.5 s."
        "$BIN/faultinj" hog --threads "$NCPU" --prio 55 --for 1500 >/dev/null 2>&1 &
        _hog=$!
        expect "" 0 --quiet-for 1700 --noise teleop_stale,ctrl_heartbeat
        wait "$_hog"
    fi
    settle RUN 300 --noise teleop_stale,ctrl_heartbeat
}
