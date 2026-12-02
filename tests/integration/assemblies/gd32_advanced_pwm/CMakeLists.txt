cmake_minimum_required(VERSION 3.31)
project(gd32_advanced_pwm LANGUAGES C ASM)
set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/assembly.toml"
    CACHE FILEPATH
    "TIMER0 complementary PWM"
)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(gd32_advanced_pwm SOURCES main.c)
nexus_target_warnings(gd32_advanced_pwm STRICT)
