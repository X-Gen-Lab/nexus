/**
 * \file            adc.c
 * \brief           Independently calibrated GD32F403 ADC0, PC0 channel 10
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_adc_ip.h"
bool nx_gd_adc_clock_profile(void) {
    return !(RCU_CFG0 & (RCU_CFG0_ADCPSC | RCU_CFG0_ADCPSC_2)) &&
           !(RCU_CFG1 & RCU_CFG1_ADCPSC_3);
}
bool nx_gd_adc_pad_correct(void) {
    return (GPIO_CTL0(GPIOC) & 15U) == 0U;
}
void nx_gd_adc_connect(nx_gd_adc_t* s) {
    s->previous_mode = GPIO_CTL0(GPIOC) & 15U;
    gpio_init(GPIOC, GPIO_MODE_AIN, GPIO_OSPEED_2MHZ, GPIO_PIN_0);
    adc_external_trigger_source_config(ADC0, ADC_ROUTINE_CHANNEL,
                                       ADC0_1_2_EXTTRIG_ROUTINE_NONE);
    adc_external_trigger_config(ADC0, ADC_ROUTINE_CHANNEL, ENABLE);
}
bool nx_gd_adc_restore(const nx_gd_adc_t* s) {
    adc_external_trigger_config(ADC0, ADC_ROUTINE_CHANNEL, DISABLE);
    adc_external_trigger_source_config(ADC0, ADC_ROUTINE_CHANNEL, 0U);
    /* SPL cannot restore an arbitrary captured four-bit MD/CTL nibble. */
    GPIO_CTL0(GPIOC) = (GPIO_CTL0(GPIOC) & ~UINT32_C(15)) | s->previous_mode;
    return (GPIO_CTL0(GPIOC) & 15U) == s->previous_mode && ADC_CTL1(ADC0) == 0U;
}
bool nx_gd_adc_data_ready(nx_time_us_t eoc_time, nx_time_us_t now) {
    /* F403 RM 12.4.5: allow one full CK_ADC after EOC. Two 1 us ticks
     * cover timer quantization even when EOC was seen just before a tick. */
    return now >= eoc_time && now - eoc_time >= 2U;
}
