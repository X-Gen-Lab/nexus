# Real UDP sockets and narrow IDF event and NimBLE boundaries.
if(UNIX)
    find_package(Threads REQUIRED)
    set(esp_connect "${NEXUS_SOURCE_DIR}/integrations/esp_idf/nexus_connect")
    nexus_google_test(nexus_esp_connect_test
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/connect_test.cpp"
            "${esp_connect}/station.c"
            "${esp_connect}/gatt.c"
        INCLUDES
            "${CMAKE_CURRENT_LIST_DIR}"
            "${esp_connect}/include"
        LIBRARIES Nexus::CoreTime Threads::Threads
    )
endif()
