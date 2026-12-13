# Host runtime contracts share one CTest graph and the production C11 targets.
# Author: Nexus Team
# The platform and host tests are siblings. Inherit the configured launcher
# here so both test directories use it without changing the parent project.
get_target_property(launcher Nexus::Config NEXUS_COMPILER_LAUNCHER)
set(CMAKE_C_COMPILER_LAUNCHER "${launcher}")
set(CMAKE_CXX_COMPILER_LAUNCHER "${launcher}")
add_subdirectory(integration)
add_subdirectory(behavior)
