# TITLE: Controller crash: armsim is SIGKILLed
# CAPTION: The arm controller crashes: SAFE_STOP with the brake line asserted, latched until an operator reset.
# EXPECT: DEGRADED:ctrl_heartbeat@CTRL_WARN -> SAFE_STOP:ctrl_heartbeat@CTRL_STOP (no arm to ack:
# EXPECT: brake line) ; stays latched after the restart ; reset -> HOLD:operator -> RUN
# BOUND: SAFE_STOP within the controller deadline (host 150 ms, QNX 25 ms) + tolerance
scenario() {
    inject kill armsim
    expect "DEGRADED:ctrl_heartbeat@$CTRL_WARN_MS/noack SAFE_STOP:ctrl_heartbeat@$CTRL_STOP_MS/noack" 2000
    restart_armsim
    sleep 0.5
    step "A restarted controller does not clear a latched SAFE_STOP: an operator reset is needed."
    need_state SAFE_STOP 100
    operator reset
    expect "HOLD:operator RUN" 3000
    settle RUN
}
