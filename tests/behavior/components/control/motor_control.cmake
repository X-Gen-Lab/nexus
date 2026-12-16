# Real C11 motor calculations have no hardware or OS test substitute.
# Author: Nexus Team
nexus_google_test(nexus_motor_control_test
    SOURCES
        "${nexus_google_root}/components/control/motor_control_test.cpp"
        "${nexus_google_root}/components/control/motor_boundaries_test.cpp"
    LIBRARIES Nexus::MotorControl
)
