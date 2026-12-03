# TITLE: Network stall during the vessel approach
# EXPECT: (approach) DEGRADED:teleop_stale@25 -> HOLD:teleop_stale@50 -> RUN, then the operator
# EXPECT: retracts to the figure-8 before the no-fly margin
# BOUND: HOLD within 50 ms (+ tolerance) while the tip descends toward the vessel
scenario() {
    note "operator starts the descent toward the vessel"
    inject path approach
    sleep 2.5
    mark
    inject stall 200
    expect "DEGRADED:teleop_stale@$TELEOP_WARN_MS HOLD:teleop_stale@$TELEOP_HOLD_MS RUN" 3000
    show_status tip_m nofly_clearance_m
    note "operator retracts"
    inject path figure8
    settle RUN 500
}
