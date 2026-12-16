# Only the rest-to-rest trajectory implementation is required.
# Author: Nexus Team
nexus_control_kernel(nexus_axis_control src/axis.c)
target_link_libraries(nexus_axis_control PUBLIC Nexus::AlgorithmsMotion)
add_library(Nexus::AxisControl ALIAS nexus_axis_control)
