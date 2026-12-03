# TITLE: Joint-velocity runaway: 12 N m torque bias on the base joint
# CAPTION: A joint runs away under a torque fault: E-stop on joint speed within 500 ms.
# EXPECT: [DEGRADED] -> [HOLD] -> ESTOP:joint_velocity (latched) ; clear ; reset -> HOLD:operator -> RUN
# BOUND: ESTOP within 500 ms of the fault; every command acknowledged
scenario() {
    inject runaway --joint 0 --torque 12
    expect "DEGRADED:joint_velocity? HOLD:joint_velocity? ESTOP:joint_velocity<500" 2000
    inject clear
    sleep 0.5
    need_state ESTOP 100
    operator reset
    expect "HOLD:operator RUN" 3000 --noise joint_velocity,joint_limit
    settle RUN
}
