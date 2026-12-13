idf_component_register(SRCS "main.c" "ble.c"
    PRIV_REQUIRES nexus_connect esp_event esp_wifi esp_netif nvs_flash bt lwip
)
