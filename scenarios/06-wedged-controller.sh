# TITLE: Wedged controller: armsim's IPC thread spins forever, heartbeats continue
# CAPTION: The controller's command thread hangs while its heartbeat still looks healthy: the ack deadline catches it.
# EXPECT: ESTOP:arm_no_ack (no ack to the keepalive; brake line; armsim killed); sentinel answers
# EXPECT: queries throughout ; restart armsim ; reset -> HOLD:operator -> RUN
# BOUND: ESTOP within keepalive + ack timeout (100 + 20 ms host, 100 + 10 ms QNX) + tolerance;
# BOUND: every sentinel query answered within SRT_TOL_RTT_MS
scenario() {
    inject wedge
    expect "ESTOP:arm_no_ack<$((KEEPALIVE_MS + ACK_MS))/noack" 2000
    show_status brake_line escalations arm_link
    restart_armsim
    operator reset
    expect "HOLD:operator RUN" 3000
    settle RUN
}
