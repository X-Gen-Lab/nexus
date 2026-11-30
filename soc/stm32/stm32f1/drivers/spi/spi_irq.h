/**
 * \file            spi_irq.h
 * \brief           Private F103 SPI2 finite interrupt owner
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_SPI_IRQ_H
#define NEXUS_STM32F1_SPI_IRQ_H
#include "drivers/spi/instance.h"

typedef struct {
    nx_stm32f1_spi_t spi;
    nx_spi_request_t* request;
    nx_time_us_t drain_deadline;
    size_t received;
    nx_result_t terminal;
    uint8_t prior_priority;
    bool vector_owned;
    bool ready;
    bool closing;
    bool draining;
} nx_stm32f1_spi_irq_t;

typedef struct {
    nx_stm32f1_spi_irq_t* port;
    GPIO_TypeDef* cs_gpio;
    uint32_t max_hz;
    uint8_t cs_pin;
    uint8_t mode;
    bool lsb_first;
} nx_stm32f1_spi_irq_endpoint_t;

#ifdef __cplusplus
extern "C" {
#endif
/** \brief Validate a cold exact SPI2 route and its owned vector. */
nx_result_t nx_stm32f1_spi_irq_admit(const nx_stm32f1_spi_irq_t* state,
                                     const nx_stm32f1_spi_config_t* config);
/** \brief Acquire the admitted controller and acquire NVIC priority control. */
nx_result_t nx_stm32f1_spi_irq_prepare(nx_stm32f1_spi_irq_t* state,
                                       const nx_stm32f1_spi_config_t* config);
/** \brief Join a live borrow and return the exact saved hardware effects. */
nx_result_t nx_stm32f1_spi_irq_close(nx_stm32f1_spi_irq_t* state);
/** \brief Move one received byte and issue at most one further byte. */
void nx_stm32f1_spi_irq(nx_stm32f1_spi_irq_t* state);

extern const nx_spi_ops_t nx_stm32f1_spi_irq_ops;
extern const nx_spi_endpoint_ops_t nx_stm32f1_spi_irq_endpoint_ops;
#ifdef __cplusplus
}
#endif
#endif
