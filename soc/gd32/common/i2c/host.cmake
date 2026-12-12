# Single selected I2C0 host. Plain two-wire builds keep their existing surface.
function(nexus_gd32_smbus_host target)
    target_compile_definitions(${target} PRIVATE NX_GD32_SMBUS_HOST=1)
    target_include_directories(
        ${target}
        PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
    )
    add_library(nexus_gd32_smbus_host INTERFACE)
    target_include_directories(
        nexus_gd32_smbus_host
        INTERFACE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
    )
    target_link_libraries(
        nexus_gd32_smbus_host
        INTERFACE ${target} Nexus::IOI2C
    )
    add_library(Nexus::GD32SmbusHost ALIAS nexus_gd32_smbus_host)
endfunction()
