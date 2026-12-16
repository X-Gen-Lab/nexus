# A fixed topology builds one planner and the shared carrier geometry.
# Author: Nexus Team
nexus_control_kernel(nexus_modulation_geometry src/modulation.c)
target_include_directories(
    nexus_modulation_geometry
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../motor/include"
)
nexus_control_kernel(nexus_modulation_phase src/phase_shunt.c)
nexus_control_kernel(nexus_modulation_bus src/single_shunt.c)
target_link_libraries(nexus_modulation_phase PUBLIC nexus_modulation_geometry)
target_link_libraries(nexus_modulation_bus PUBLIC nexus_modulation_geometry)
add_library(Nexus::ModulationPhase ALIAS nexus_modulation_phase)
add_library(Nexus::ModulationBus ALIAS nexus_modulation_bus)

nexus_control_kernel(nexus_modulation_control src/dispatch.c)
target_link_libraries(
    nexus_modulation_control
    PUBLIC Nexus::ModulationPhase Nexus::ModulationBus
)
add_library(Nexus::ModulationControl ALIAS nexus_modulation_control)
