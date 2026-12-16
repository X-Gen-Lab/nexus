# Application-selected numerical motor kernel.
# Author: Nexus Team
nexus_control_kernel(nexus_motor_control src/motor.c)
add_library(Nexus::MotorControl ALIAS nexus_motor_control)
