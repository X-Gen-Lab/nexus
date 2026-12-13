idf_component_register(SRCS "station.c" "gatt.c"
    INCLUDE_DIRS "include"
    REQUIRES nexus
    PRIV_REQUIRES esp_event esp_wifi esp_netif lwip bt
)
if(NOT CONFIG_BT_NIMBLE_ENABLED OR NOT CONFIG_BT_NIMBLE_GATT_SERVER)
    message(FATAL_ERROR "nexus_connect requires the IDF NimBLE GATT server")
endif()
