/**
 * \file            esp_wifi.h
 * \brief           IDF station event identities.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_WIFI_H
#define NEXUS_TEST_ESP_WIFI_H
#include "esp_event.h"
#ifdef __cplusplus
extern "C" {
#endif
extern esp_event_base_t WIFI_EVENT;
extern esp_event_base_t IP_EVENT;
enum {
    WIFI_EVENT_STA_DISCONNECTED,
    WIFI_EVENT_STA_STOP,
    IP_EVENT_STA_GOT_IP,
    IP_EVENT_STA_LOST_IP
};
#ifdef __cplusplus
}
#endif
#endif
