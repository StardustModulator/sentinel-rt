# TITLE: Operator E-stop through /dev/sentinel, then reset
# CAPTION: The operator presses E-stop by writing to /dev/sentinel; a reset brings the arm back.
# EXPECT: ESTOP:operator (latched for as long as it takes) ; reset -> HOLD:operator -> RUN
# BOUND: ESTOP in force (acked) within SRT_TOL_ACK_US
scenario() {
    operator estop
    expect "ESTOP:operator" 1000
    sleep 0.5
    need_state ESTOP 100
    operator reset
    expect "HOLD:operator RUN" 3000
    settle RUN
}
