# Exact GD32F470ZGT6 retained Alarm B consumer.
# Author: Nexus Team
cmake_minimum_required(VERSION 3.31)
project(nexus_gd32f470_alarm_b LANGUAGES C ASM)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_LIST_DIR}/assembly.toml")
nexus_add_firmware(nexus_gd32f470_alarm_b SOURCES main.c)
nexus_target_warnings(nexus_gd32f470_alarm_b STRICT)
