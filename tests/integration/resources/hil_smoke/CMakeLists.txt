cmake_minimum_required(VERSION 3.31)
project(hil_smoke LANGUAGES C ASM)

find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
nexus_add_firmware(hil_smoke SOURCES main.c)
nexus_target_warnings(hil_smoke STRICT)
