# Calibrated current observations have no ADC or device dependency.
# Author: Nexus Team
nexus_control_kernel(nexus_current_control src/current.c)
add_library(Nexus::CurrentControl ALIAS nexus_current_control)
