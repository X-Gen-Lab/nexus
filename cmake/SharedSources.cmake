# Common source ownership for standalone targets and SDK components.
get_filename_component(nx_base "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(nx_core_time_sources "${nx_base}/core/src/time.c")
set(nx_core_request_sources "${nx_base}/core/src/request.c")
set(nx_core_memory_region_sources "${nx_base}/core/src/memory_region.c")
set(nx_core_lifecycle_sources "${nx_base}/core/src/lifecycle.c")
set(nx_io_gpio_sources
    "${nx_base}/io/src/api/gpio.c"
    "${nx_base}/io/src/api/pin_state.c"
)
set(nx_io_uart_sources
    "${nx_base}/io/src/api/uart.c"
    "${nx_base}/io/src/api/uart_format.c"
)
# Polling-only hosts need neither DMA transactions nor software bus recovery.
set(nx_io_spi_sources "${nx_base}/io/src/api/spi.c")
set(nx_io_spi_async_sources "${nx_base}/io/src/api/spi_async.c")
set(nx_io_spi_frames_sources "${nx_base}/io/src/api/spi_frames.c")
set(nx_io_spi_transaction_sources
    "${nx_base}/io/src/mechanisms/spi_transaction.c"
)
set(nx_io_spi_dma_transaction_sources
    "${nx_base}/io/src/mechanisms/spi_dma_owner_binding.c"
    "${nx_base}/io/src/mechanisms/spi_dma_sequence.c"
    "${nx_base}/io/src/mechanisms/spi_dma_transaction.c"
)
set(nx_io_i2c_sources "${nx_base}/io/src/api/i2c.c")
set(nx_io_i2c_async_sources "${nx_base}/io/src/api/i2c_async.c")
set(nx_io_i2c_bus_clear_sources "${nx_base}/io/src/mechanisms/i2c_bus_clear.c")
set(nx_io_pwm_sources "${nx_base}/io/src/api/timer.c")
set(nx_io_exti_sources "${nx_base}/io/src/api/exti.c")
set(nx_io_watchdog_sources "${nx_base}/io/src/api/watchdog.c")
set(nx_io_wake_sources "${nx_base}/io/src/mechanisms/wake.c")
set(nx_io_dma_sources "${nx_base}/io/src/mechanisms/dma.c")
set(nx_os_wait_sources "${nx_base}/os/wait.c")
set(nx_freertos_sources
    "${nx_base}/os/freertos/freertos.c"
    "${nx_base}/os/freertos/task_runtime.c"
)
