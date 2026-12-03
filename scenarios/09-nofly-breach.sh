# TITLE: No-fly breach: the operator steers into the vessel's safety margin
# CAPTION: The operator steers toward the vessel: the sentinel holds the arm before the tip reaches the no-fly sphere.
# EXPECT: DEGRADED:nofly_zone -> HOLD:nofly_zone (latched) ; retract + reset -> RUN (grace window)
# BOUND: HOLD before the tip reaches the vessel surface (clearance >= 0); acked
scenario() {
    inject path approach
    expect "DEGRADED:nofly_zone HOLD:nofly_zone" 12000
    show_status tip_m nofly_clearance_m
    sleep 0.5
    need_state HOLD 100
    step "The operator retracts and resets: a grace window allows the retreat."
    inject path figure8
    operator reset
    expect "DEGRADED:nofly_zone? RUN" 4000
    settle RUN
}
