/**
 * \file            esp_event.h
 * \brief           Model the IDF default event loop API.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_EVENT_H
#define NEXUS_TEST_ESP_EVENT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int esp_err_t;
typedef void* esp_event_handler_instance_t;
typedef const char* esp_event_base_t;
typedef void (*esp_event_handler_t)(void*, esp_event_base_t, int32_t, void*);
#define ESP_OK             0
#define ESP_ERR_NO_MEM     1
#define ESP_EVENT_ANY_BASE NULL
#define ESP_EVENT_ANY_ID   (-1)
esp_err_t
esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
                                    esp_event_handler_t callback, void* context,
                                    esp_event_handler_instance_t* instance);
esp_err_t
esp_event_handler_instance_unregister(esp_event_base_t base, int32_t id,
                                      esp_event_handler_instance_t instance);
#ifdef __cplusplus
}
#endif
#endif
