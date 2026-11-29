/**
 * \file            cdc_acm.h
 * \brief           One static full-speed CDC ACM echo fixture.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F107_CDC_ACM_H
#define NEXUS_TEST_F107_CDC_ACM_H
#include "usb_device_stack.h"
#ifdef __cplusplus
extern "C" {
#endif
nx_result_t nx_test_f107_cdc_start(const nx_usb_device_profile_t* profile,
                                   const nx_usb_activation_port_t* activation);
nx_result_t nx_test_f107_cdc_step(void);
nx_result_t nx_test_f107_cdc_stop(void);
#ifdef __cplusplus
}
#endif
#endif
