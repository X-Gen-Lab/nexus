/**
 * \file            esp_err.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_ERR_H
#define NEXUS_TEST_ESP_ERR_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int esp_err_t;
#define ESP_OK                   0
#define ESP_FAIL                 (-1)
#define ESP_ERR_TIMEOUT          100
#define ESP_ERR_INVALID_RESPONSE 101
#define ESP_ERR_INVALID_STATE    102
#define ESP_ERR_NO_MEM           103
#define ESP_ERR_NOT_FOUND        104
#ifdef __cplusplus
}
#endif
#endif
