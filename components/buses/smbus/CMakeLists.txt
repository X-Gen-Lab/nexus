# Packet PEC and the blocking operation need only the synchronous I2C port.
# Author: Nexus Team
add_library(nexus_smbus_transaction STATIC EXCLUDE_FROM_ALL src/smbus.c)
nexus_apply_target_policy(nexus_smbus_transaction)
target_include_directories(
    nexus_smbus_transaction
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_smbus_transaction
    PUBLIC Nexus::IOI2C
    PRIVATE Nexus::CoreTime Nexus::Arch nexus_build_options nexus_owned_warnings
)
add_library(Nexus::SMBusTransaction ALIAS nexus_smbus_transaction)

# Explicit full consumers and mixed assemblies share the packet implementation.
add_library(nexus_smbus STATIC EXCLUDE_FROM_ALL src/smbus_async.c)
nexus_apply_target_policy(nexus_smbus)
target_link_libraries(
    nexus_smbus
    PUBLIC Nexus::SMBusTransaction Nexus::IOI2CAsync
    PRIVATE Nexus::CoreTime Nexus::Arch nexus_build_options nexus_owned_warnings
)
add_library(Nexus::SMBus ALIAS nexus_smbus)

# Firmware and both binding scopes must select the same resolved capability.
set(smbus_target nexus_smbus)
if(
    NEXUS_SELECTED_CONTROLLERS MATCHES "(^|;)i2c/[^/;]+/smbus-host-poll(;|$)"
    AND NOT "i2c_async" IN_LIST NEXUS_REQUIRED_IO_DOMAINS
)
    set(smbus_target nexus_smbus_transaction)
endif()
add_library(Nexus::SMBusSelected ALIAS ${smbus_target})
set_target_properties(
    ${smbus_target}
    PROPERTIES
        NEXUS_BINDINGS_USAGE_TARGET Nexus::SMBusSelected
        NEXUS_BINDINGS_API_TARGET Nexus::SMBusSelected
)
