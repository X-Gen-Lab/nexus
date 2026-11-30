/**
 * \file            st_echo.h
 * \brief           Static fixture state for the paired vendor Bulk class.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ST_HOST_ECHO_H
#define NEXUS_TEST_ST_HOST_ECHO_H
#include "usb_host_stack.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t buffer[64];
    uint8_t pipes[2];
    uint8_t opened;
    uint8_t phase;
    nx_result_t result;
} nx_test_st_host_echo_t;

/** \brief Construct the vendor class with caller-provided echo state. */
USBH_ClassTypeDef nx_test_st_host_echo(nx_test_st_host_echo_t* state);
#ifdef __cplusplus
}
#endif
#endif
