cmake_minimum_required(VERSION 3.22)
set(EXTRA_COMPONENT_DIRS
    "${NEXUS_ROOT}/integrations/esp_idf/nexus"
    "${NEXUS_ROOT}/integrations/esp_idf/nexus_connect"
)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nexus_connect_check)
