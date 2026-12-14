if(UNIX)
    nexus_google_test(nexus_esp_socket_test
        SOURCES
            "${nexus_google_root}/esp_network/socket_test.cpp"
            "${NEXUS_SOURCE_DIR}/integrations/esp_idf/nexus/socket.c"
        INCLUDES
            "${NEXUS_SOURCE_DIR}/integrations/esp_idf/nexus/include"
            "${NEXUS_SOURCE_DIR}/components/protocols/network/include"
        LIBRARIES Nexus::CoreTime
    )
endif()
