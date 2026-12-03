# TITLE: Controller hang: armsim's 1 kHz loop freezes for 400 ms
# CAPTION: The arm controller's 1 kHz loop freezes: the slow-down is never acknowledged, so the sentinel E-stops and kills it.
# EXPECT: DEGRADED:ctrl_heartbeat@CTRL_WARN (command not applied) -> ESTOP:arm_no_ack (brake line,
# EXPECT: armsim killed) ; restart armsim ; reset -> HOLD:operator -> RUN
# BOUND: ESTOP within ctrl_warn + ack timeout (host 20 + 20 ms, QNX 5 + 10 ms) + tolerance
scenario() {
    inject freeze 400
    expect "DEGRADED:ctrl_heartbeat@$CTRL_WARN_MS/noack ESTOP:arm_no_ack<$((CTRL_WARN_MS + ACK_MS))/noack" 2000
    show_status brake_line escalations
    restart_armsim
    operator reset
    expect "HOLD:operator RUN" 3000
    settle RUN
}
