# Feedback carries Axis values. Only applications executing Axis link its code.
# Author: Nexus Team
nexus_control_kernel(nexus_drive_control src/drive.c)
target_link_libraries(nexus_drive_control PUBLIC Nexus::MotorControl)
target_include_directories(
    nexus_drive_control
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../axis/include"
        "${root}/components/algorithms/include"
)
if(TARGET Nexus::Arch)
    target_link_libraries(nexus_drive_control PRIVATE Nexus::Arch)
else()
    target_include_directories(
        nexus_drive_control
        PRIVATE "${root}/arch/include"
    )
endif()
add_library(Nexus::DriveControl ALIAS nexus_drive_control)
