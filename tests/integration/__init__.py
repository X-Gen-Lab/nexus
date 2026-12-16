"""Maintained platform integration contracts."""

# Shared by both integration and testing. It defines link_fixture, no TestCase.
SUPPORT_MODULES = ("resources/test_evidence_support.py",)

# Standalone engineering fixtures have no Python package marker. Keep their
# entry points explicit, independently of unittest's package traversal.
STANDALONE_MODULES = (
    *(f"assemblies/{fixture}/test_package.py" for fixture in (
        "gd32_advanced_pwm", "gd32_bonded_gpio", "gd32_exti",
        "gd32_gpio_open_drain", "gd32_iref", "gd32_pwm_group",
        "gd32_spi5_quad", "gd32_spi_words", "gd32_timer_inputs",
        "gd32_window_watchdog", "gd32f403_adc", "gd32f403_bonded_gpio",
        "gd32f403_exti", "gd32f403_fwdgt", "gd32f403_rtc",
        "gd32f403_spi0_quad", "gd32f403_stop", "gd32f407_clock",
        "gd32f470_8080", "gd32f470_adc", "gd32f470_adc_finite",
        "gd32f470_alarm_b", "gd32f470_dac_trigger", "gd32f470_dci",
        "gd32f470_exmc", "gd32f470_flash", "gd32f470_i2c_target",
        "gd32f470_ipa", "gd32f470_mmc", "gd32f470_nand",
        "gd32f470_pccard", "gd32f470_rmii", "gd32f470_rtc_smooth",
        "gd32f470_sdio", "gd32f470_sdio_functions", "gd32f470_sdio_memory",
        "gd32f470_sdram", "gd32f470_smbus", "gd32f470_spi_dma",
        "gd32f470_sqpi", "gd32f470_tli", "gd32f470_uart_rx_dma",
        "gd32f470_usb_cdc", "gd32f470_usb_msc", "gd32f470_usbfs",
        "gd32f470_usbhost", "gd32f470_usbhs", "gd32f4xx_clock",
        "gd32f4xx_ctc", "gd32f4xx_dac", "gd32f4xx_entropy",
        "gd32f4xx_pwm", "gd32f4xx_rtc", "gd32f4xx_stop",
    )),
    "assemblies/gd32_family_matrix/test_family_matrix.py",
    "assemblies/gd32f403_flash/test_flash.py",
    "assemblies/gd32f403_gpio/test_can.py",
    "assemblies/gd32f403_gpio/test_clock_profile.py",
    "providers/declarative_gd32f470/testing/test_supplier_admission.py",
)
