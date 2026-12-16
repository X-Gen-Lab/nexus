# Bounded RTU protocol with explicit register and settled RS485 ports.
# Author: Nexus Team
add_library(nexus_modbus_pdu STATIC EXCLUDE_FROM_ALL src/register_pdu.c)
target_include_directories(
    nexus_modbus_pdu
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/private"
)
target_link_libraries(
    nexus_modbus_pdu
    PRIVATE nexus_abi_options nexus_owned_warnings nexus_build_options
)

add_library(nexus_modbus STATIC EXCLUDE_FROM_ALL src/modbus_rtu.c)
target_include_directories(
    nexus_modbus
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/private"
)
target_link_libraries(
    nexus_modbus
    PUBLIC Nexus::CoreTypes
    PRIVATE
        Nexus::CoreTime
        nexus_modbus_pdu
        nexus_owned_warnings
        nexus_build_options
)
add_library(Nexus::ModbusRTU ALIAS nexus_modbus)
