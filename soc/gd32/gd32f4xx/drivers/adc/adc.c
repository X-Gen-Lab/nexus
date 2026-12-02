/**
 * \file            adc.c
 * \brief           Independently calibrated GD32F470 ADC0, PC0 channel 10
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_adc_ip.h"
bool nx_gd_adc_clock_profile(void) {
    return ADC_SYNCCTL == 0U;
}
bool nx_gd_adc_pad_correct(void) {
    return (GPIO_CTL(GPIOC) & 3U) == GPIO_MODE_ANALOG &&
           (GPIO_PUD(GPIOC) & 3U) == 0U;
}
void nx_gd_adc_connect(nx_gd_adc_t* s) {
    s->previous_mode = GPIO_CTL(GPIOC) & 3U;
    s->previous_pull = GPIO_PUD(GPIOC) & 3U;
    gpio_mode_set(GPIOC, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, GPIO_PIN_0);
}
bool nx_gd_adc_restore(const nx_gd_adc_t* s) {
    gpio_mode_set(GPIOC, s->previous_mode, s->previous_pull, GPIO_PIN_0);
    return (GPIO_CTL(GPIOC) & 3U) == s->previous_mode &&
           (GPIO_PUD(GPIOC) & 3U) == s->previous_pull;
}
bool nx_gd_adc_data_ready(nx_time_us_t eoc_time, nx_time_us_t now) {
    /* At APB2/2 the acquisition delay in F47x limitation 2.4.3 is inapplicable.
     */
    return now >= eoc_time;
}
