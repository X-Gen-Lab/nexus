# The coupled ADC owner reuses the timer hardware without a public PWM port.
if("complementary-pwm" IN_LIST f1_advanced_pwm OR f1_pwm_adc)
    target_sources(nexus_soc_stm32f1 PRIVATE advanced_pwm.c)
endif()
