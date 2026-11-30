/**
 * \file            uart_dma_route.h
 * \brief           Fixed UART DMA request and interrupt routing by device.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_UART_DMA_ROUTE_H
#define NEXUS_STM32F1_UART_DMA_ROUTE_H
#include "private/hardware.h"

#if defined(STM32F103xB)
#define UART_DMA_PORT        USART2
#define UART_DMA_PORT_IRQ    USART2_IRQn
#define UART_DMA_PORT_GATE   RCC_APB1ENR_USART2EN
#define UART_DMA_ENGINE      DMA1
#define UART_DMA_ENGINE_GATE RCC_AHBENR_DMA1EN
#define UART_DMA_RX_CHANNEL  DMA1_Channel6
#define UART_DMA_RX_IRQ      DMA1_Channel6_IRQn
#define UART_DMA_RX_TC       DMA_ISR_TCIF6
#define UART_DMA_RX_HT       DMA_ISR_HTIF6
#define UART_DMA_RX_TE       DMA_ISR_TEIF6
#define UART_DMA_TX_CHANNEL  DMA1_Channel7
#define UART_DMA_TX_IRQ      DMA1_Channel7_IRQn
#define UART_DMA_TX_TC       DMA_ISR_TCIF7
#define UART_DMA_TX_HT       DMA_ISR_HTIF7
#define UART_DMA_TX_TE       DMA_ISR_TEIF7
#elif defined(STM32F103xE) && defined(NEXUS_STM32F1_UART4)
#define UART_DMA_PORT        UART4
#define UART_DMA_PORT_IRQ    UART4_IRQn
#define UART_DMA_PORT_GATE   RCC_APB1ENR_UART4EN
#define UART_DMA_ENGINE      DMA2
#define UART_DMA_ENGINE_GATE RCC_AHBENR_DMA2EN
#define UART_DMA_RX_CHANNEL  DMA2_Channel3
#define UART_DMA_RX_IRQ      DMA2_Channel3_IRQn
#define UART_DMA_RX_TC       DMA_ISR_TCIF3
#define UART_DMA_RX_HT       DMA_ISR_HTIF3
#define UART_DMA_RX_TE       DMA_ISR_TEIF3
#define UART_DMA_TX_CHANNEL  DMA2_Channel5
#define UART_DMA_TX_IRQ      DMA2_Channel4_5_IRQn
#define UART_DMA_TX_TC       DMA_ISR_TCIF5
#define UART_DMA_TX_HT       DMA_ISR_HTIF5
#define UART_DMA_TX_TE       DMA_ISR_TEIF5
#define UART_DMA_TX_IRQ_PEER DMA2_Channel4

_Static_assert(UART_DMA_PORT_IRQ == 52 && UART_DMA_RX_IRQ == 58 &&
                   UART_DMA_TX_IRQ == 59,
               "F103ZE UART4 and DMA2 startup vectors");
#else
#error "UART DMA requires the reviewed F103xB USART2 or F103ZE UART4 route"
#endif

/** \brief Withdraw DMA addresses after the channel can no longer access them.
 */
static inline bool
nx_stm32f1_uart_dma_clear_addresses(DMA_Channel_TypeDef* channel) {
    NX_STM32F1_WRITE(&channel->CPAR, 0U);
    NX_STM32F1_WRITE(&channel->CMAR, 0U);
    nx_arch_dsb();
    return channel->CPAR == 0U && channel->CMAR == 0U;
}

#endif
