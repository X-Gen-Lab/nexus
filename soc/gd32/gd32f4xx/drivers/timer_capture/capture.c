/**
 * \file capture.c
 * \brief TIMER3 CH0 AF2 and bounded edge capture with read-to-clear CCR.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "capture.h"
#include "dispatch_checks.h"

static const nx_gd_timer_input_hw_t hw = {TIMER3,
                                          GPIOB,
                                          RCU_AHB1EN_PBEN,
                                          GPIO_PIN_6,
                                          GPIO_CTL_CTL6,
                                          GPIO_AFSEL0_SEL6,
                                          UINT32_C(2) << 24,
                                          RCU_APB1EN_TIMER3EN,
                                          RCU_TIMER3,
                                          RCU_TIMER3RST,
                                          TIMER3_IRQn};
static bool control_overlap(const void* out, size_t n) {
    return nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)TIMER3,
                                  0x54U) ||
           nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)GPIOB,
                                  0x30U) ||
           nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)RCU, 0x100U);
}
static nx_result_t initialize(nx_timer_capture_controller_t* port,
                              const nx_timer_capture_config_t* config);
static nx_result_t release(nx_timer_capture_controller_t* port);
static void capture_irq(nx_timer_capture_controller_t* port);
#define NX_CAPTURE_CR1            TIMER_CTL0(TIMER3)
#define NX_CAPTURE_CR2            TIMER_CTL1(TIMER3)
#define NX_CAPTURE_SMCR           TIMER_SMCFG(TIMER3)
#define NX_CAPTURE_PSC            TIMER_PSC(TIMER3)
#define NX_CAPTURE_ARR            TIMER_CAR(TIMER3)
#define NX_CAPTURE_CCR1           TIMER_CH0CV(TIMER3)
#define NX_CAPTURE_CCR2           TIMER_CH1CV(TIMER3)
#define NX_CAPTURE_CCR3           TIMER_CH2CV(TIMER3)
#define NX_CAPTURE_CCR4           TIMER_CH3CV(TIMER3)
#define NX_CAPTURE_CCMR1          TIMER_CHCTL0(TIMER3)
#define NX_CAPTURE_CCMR2          TIMER_CHCTL1(TIMER3)
#define NX_CAPTURE_CCER           TIMER_CHCTL2(TIMER3)
#define NX_CAPTURE_DIER           TIMER_DMAINTEN(TIMER3)
#define NX_CAPTURE_EGR            TIMER_SWEVG(TIMER3)
#define NX_CAPTURE_SR             TIMER_INTF(TIMER3)
#define NX_CAPTURE_INITIALIZE     initialize
#define NX_CAPTURE_IRQ            capture_irq
#define NX_CAPTURE_RELEASE        release
#define NX_CAPTURE_OPS            nx_gd_capture_ops
#define NX_CAPTURE_HZ             UINT32_C(16000000)
#define NX_CAPTURE_VECTOR_QUIET() nx_gd_timer_input_quiet(TIMER3_IRQn)
#define NX_CAPTURE_ACCESS_READY() nx_gd_timer_input_live(&hw)
#define NX_CAPTURE_CLOCK_READY(channel)                                        \
    ((channel) == 1U && NX_CAPTURE_ACCESS_READY() &&                           \
     nx_gd_timer_input_pads_live(&hw))
#define NX_CAPTURE_CONTROL_OVERLAP(ptr, n) control_overlap((ptr), (n))
#define NX_CAPTURE_STORAGE_OVERLAP(port, ptr, n)                               \
    nx_io_dispatch_overlap((port), sizeof(nx_gd_capture_t), (ptr), (n))
#include "timer_capture/timer_capture_impl.h"

nx_result_t nx_gd_capture_prepare(nx_gd_capture_t* p,
                                  const nx_timer_capture_config_t* config,
                                  uint8_t priority) {
    if (!p || !config || priority >= 16U || config->channel != 1U ||
        config->timer_hz != NX_CAPTURE_HZ || !config->exclusive ||
        !config->tick_hz || NX_CAPTURE_HZ % config->tick_hz ||
        NX_CAPTURE_HZ / config->tick_hz > 65536U || config->filter > 15U ||
        config->edge > NX_TIMER_EDGE_BOTH)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd_timer_input_acquire(&p->lease, &hw);
    if (r != NX_SUCCESS)
        return r;
    r = initialize(&p->capture, config);
    return r == NX_SUCCESS ? nx_gd_timer_input_vector(&p->lease, priority) : r;
}
/* A count is meaningful only in the units and input mode declared at open. */
static bool capture_source(const nx_timer_capture_controller_t* capture) {
    const nx_timer_capture_config_t* cfg = capture->config;
    return NX_CAPTURE_CLOCK_READY(1U) &&
           TIMER_PSC(TIMER3) == cfg->timer_hz / cfg->tick_hz - 1U &&
           TIMER_CAR(TIMER3) == UINT16_MAX &&
           TIMER_CTL0(TIMER3) == TIMER_CTL0_CEN && TIMER_SMCFG(TIMER3) == 0U &&
           TIMER_CTL1(TIMER3) == 0U &&
           TIMER_CHCTL0(TIMER3) == capture_mode(cfg) &&
           TIMER_CHCTL1(TIMER3) == 0U &&
           TIMER_CHCTL2(TIMER3) ==
               (capture_polarity(cfg) | TIMER_CHCTL2_CH0EN) &&
           TIMER_DMAINTEN(TIMER3) == TIMER_DMAINTEN_CH0IE;
}
void nx_gd_capture_irq(nx_gd_capture_t* p) {
    if (!p || !p->capture.initialized)
        return;
    if (!NX_CAPTURE_CLOCK_READY(1U) ||
        (p->capture.running && !p->capture.draining &&
         !capture_source(&p->capture))) {
        if (p->capture.running && !p->capture.draining) {
            capture_loss(&p->capture, NX_TIMER_CAPTURE_RING_LOSS);
            p->capture.draining = true;
            if (NX_CAPTURE_ACCESS_READY())
                timer_interrupt_disable(TIMER3, TIMER_INT_CH0);
        }
        return;
    }
    capture_irq(&p->capture);
}
nx_result_t nx_gd_capture_close(nx_gd_capture_t* p) {
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!p)
        return NX_ERROR_INVALID;
    if (p->capture.config) {
        nx_result_t r = capture_stop(&p->capture);
        if (r != NX_SUCCESS)
            return r;
        r = nx_gd_timer_input_unvector(&p->lease);
        if (r != NX_SUCCESS)
            return r;
        r = release(&p->capture);
        if (r != NX_SUCCESS)
            return r;
    }
    return nx_gd_timer_input_release(&p->lease);
}
