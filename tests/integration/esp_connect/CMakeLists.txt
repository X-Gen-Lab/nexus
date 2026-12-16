cmake_minimum_required(VERSION 3.22)
set(EXTRA_COMPONENT_DIRS
    "${NEXUS_ROOT}/integrations/esp_idf/nexus"
    "${NEXUS_ROOT}/integrations/esp_idf/nexus_connect"
)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(NEXUS_IDF_EXTENSIONS socket)
project(nexus_connect_check)
