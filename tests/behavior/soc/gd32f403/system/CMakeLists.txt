cmake_minimum_required(VERSION 3.31)
project(gd32f403_system_test LANGUAGES C CXX)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../../../.." ABSOLUTE)
set(soc "${root}/soc/gd32/gd32f403")
set(vendor "${root}/vendors/gigadevice/gd32f403/Firmware")
set(spl "${vendor}/GD32F403_standard_peripheral")
set(model "${root}/tests/support/arm/cmsis_host")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_subdirectory("${root}/ext/googletest" googletest EXCLUDE_FROM_ALL)
add_executable(
    gd32f403_system_test
    system_test.cpp
    "${root}/tests/behavior/platform/platform_model.c"
    "${soc}/system.c"
    "${spl}/Source/gd32f403_rcu.c"
    "${spl}/Source/gd32f403_timer.c"
)
target_include_directories(
    gd32f403_system_test
    PRIVATE
        "${soc}"
        "${root}/core/include"
        "${root}/platform/include"
        "${root}/platform/private"
        "${root}/tests/behavior/platform"
        "${root}/io/include"
        "${root}/arch/include"
        "${model}"
)
target_include_directories(
    gd32f403_system_test
    SYSTEM
    PRIVATE
        "${vendor}/CMSIS/GD/GD32F403/Include"
        "${spl}/Include"
        "${root}/vendors/arm/CMSIS_6/CMSIS/Core/Include"
)
target_compile_definitions(
    gd32f403_system_test
    PRIVATE NEXUS_CMSIS_HOST_MODEL=1
)
target_compile_options(
    gd32f403_system_test
    PRIVATE
        -Wall
        -Wextra
        -Werror
        -Wpedantic
        -Wconversion
        -Wshadow
        -ffunction-sections
        -fdata-sections
        "-include${model}/compiler.h"
        "-include${CMAKE_CURRENT_LIST_DIR}/nvic_model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes;-Wmissing-prototypes;-Wno-int-to-pointer-cast>"
)
set_source_files_properties(
    "${spl}/Source/gd32f403_rcu.c"
    "${spl}/Source/gd32f403_timer.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-conversion"
)
target_link_options(gd32f403_system_test PRIVATE -Wl,--gc-sections)
target_link_libraries(gd32f403_system_test PRIVATE GTest::gtest_main)
enable_testing()
add_test(NAME gd32f403_system COMMAND gd32f403_system_test)
