# TITLE: No-fly breach: the operator steers into the vessel's safety margin
# EXPECT: DEGRADED:nofly_zone -> HOLD:nofly_zone (latched) ; retract + reset -> RUN (grace window)
# BOUND: HOLD before the tip reaches the vessel surface (clearance >= 0); acked
scenario() {
    inject path approach
    expect "DEGRADED:nofly_zone HOLD:nofly_zone" 12000
    show_status tip_m nofly_clearance_m
    sleep 0.5
    need_state HOLD 100
    note "operator retracts to the figure-8 and resets: the grace window allows the retreat"
    inject path figure8
    operator reset
    expect "DEGRADED:nofly_zone? RUN" 4000
    settle RUN
}
