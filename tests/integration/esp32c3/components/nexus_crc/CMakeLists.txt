# The probe exports only the scalar CRC and the value types in its public API.
set(root "${CMAKE_CURRENT_LIST_DIR}/../../../../..")
idf_component_register(
    SRCS "${root}/components/algorithms/src/crc.c"
    INCLUDE_DIRS "${root}/components/algorithms/include" "${root}/core/include"
    REQUIRED_IDF_TARGETS esp32c3
)
