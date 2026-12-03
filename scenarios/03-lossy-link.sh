# TITLE: Lossy link: 60 % of teleop cycles dropped for 2 s
# CAPTION: 60 % of operator commands are lost: short slow-downs and holds come and go; nothing latches.
# EXPECT: DEGRADED:teleop_stale / short HOLDs come and go -> RUN; never SAFE_STOP or ESTOP
# BOUND: no latched state; RUN within 5 s of the start
scenario() {
    inject drop 60 --for 2000
    expect "DEGRADED:teleop_stale" 1500 --noise teleop_stale
    expect "" 0 --quiet-for 2200 --noise teleop_stale
    expect "RUN?" 3000 --noise teleop_stale
    settle RUN 300 --noise teleop_stale
}
