/**
 * \file            sdio.c
 * \brief           Bounded SDHC PIO sessions on the GD32F470 SDIO host
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "sdio.h"
#include "dispatch_checks.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_sdio.h"
#include "nexus/arch/arch.h"
#include "sdio_transport.h"
#include <string.h>

#define SOURCE                                                                 \
    (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_IRC48MSTB)
#define BANKS (RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN)
#define COMMAND_FLAGS                                                          \
    (SDIO_STAT_CCRCERR | SDIO_STAT_CMDTMOUT | SDIO_STAT_CMDRECV |              \
     SDIO_STAT_CMDSEND)
#define DATA_ERRORS                                                            \
    (SDIO_STAT_DTCRCERR | SDIO_STAT_DTTMOUT | SDIO_STAT_RXORE |                \
     SDIO_STAT_TXURE | SDIO_STAT_STBITE)
#define ACTIVE      (SDIO_STAT_CMDRUN | SDIO_STAT_RXRUN | SDIO_STAT_TXRUN)
#define R1_ERRORS   UINT32_C(0xffffe008)
#define IDENT_CLOCK (SDIO_CLKCTL_CLKEN | UINT32_C(238))
#define R1_READY    UINT32_C(0x100)
#define OCR_VOLTAGE UINT32_C(0x00300000)

enum {
    OSCILLATOR = 1U,
    MUX = 2U,
    HOST_GATE = 4U,
    PADS = 8U,
    CONFIGURED = 16U,
    REGISTERS = 32U,
    READY_EVENT = 64U
};
bool nx_gd32_sdio_task_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
bool nx_gd32_sdio_external(const void* p, size_t n) {
    return !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)SDIO,
                                   0x100U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)RCU_BASE,
                                   0x100U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)GPIOC,
                                   0x400U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)GPIOD, 0x400U);
}
static bool foreign_clock(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_USBHSEN) ||
           (RCU_AHB2EN & (RCU_AHB2EN_USBFSEN | RCU_AHB2EN_TRNGEN)) ||
           (RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) ||
           (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIE);
}
static bool accessible(void) {
    return (RCU_APB2EN & RCU_APB2EN_SDIOEN) &&
           !(RCU_APB2RST & RCU_APB2RST_SDIORST);
}
static uint32_t c_pins(const nx_gd32_sdio_t* s) {
    return s->config->bus_width == 4U ? UINT32_C(0x1f00)
                                      : GPIO_PIN_8 | GPIO_PIN_12;
}
static uint32_t c_fields(const nx_gd32_sdio_t* s) {
    return s->config->bus_width == 4U ? UINT32_C(0x03ff0000)
                                      : (3U << 16U) | (3U << 24U);
}
static uint32_t c_afmask(const nx_gd32_sdio_t* s) {
    return s->config->bus_width == 4U ? UINT32_C(0x000fffff)
                                      : (15U << 0U) | (15U << 16U);
}
static bool pads_valid(const nx_gd32_sdio_t* s) {
    const uint32_t fields = c_fields(s);
    const uint32_t alternating = UINT32_C(0xaaaaaaaa) & fields;
    const uint32_t af = s->config->bus_width == 4U ? UINT32_C(0x000ccccc)
                                                   : (12U << 0U) | (12U << 16U);
    return (GPIO_CTL(GPIOC) & fields) == alternating &&
           (GPIO_PUD(GPIOC) & fields) == 0U &&
           (GPIO_OSPD(GPIOC) & fields) == alternating &&
           (GPIO_OMODE(GPIOC) & c_pins(s)) == 0U &&
           (GPIO_AFSEL1(GPIOC) & c_afmask(s)) == af &&
           (GPIO_CTL(GPIOD) & (3U << 4U)) == (2U << 4U) &&
           (GPIO_PUD(GPIOD) & (3U << 4U)) == 0U &&
           (GPIO_OSPD(GPIOD) & (3U << 4U)) == (2U << 4U) &&
           (GPIO_OMODE(GPIOD) & GPIO_PIN_2) == 0U &&
           (GPIO_AFSEL0(GPIOD) & (15U << 8U)) == (12U << 8U);
}
bool nx_gd32_sdio_domain_live(nx_gd32_sdio_t* s) {
    if (!s || !s->config || s->history_lost)
        return false;
    if (!accessible()) {
        if (s->effects & REGISTERS)
            s->history_lost = true;
        return false;
    }
    if (!nx_gd32_system_ready() || (RCU_AHB1EN & BANKS) != BANKS ||
        (RCU_ADDCTL & SOURCE) != SOURCE ||
        (RCU_AHB1RST & (RCU_AHB1RST_PCRST | RCU_AHB1RST_PDRST)))
        return false;
    const uint32_t width = s->width == 4U ? SDIO_BUSMODE_4BIT : 0U;
    return pads_valid(s) && SDIO_CLKCTL == (IDENT_CLOCK | width) &&
           SDIO_PWRCTL == SDIO_POWER_ON;
}
bool nx_gd32_sdio_transport_live(nx_gd32_sdio_t* s) {
    return nx_gd32_sdio_domain_live(s) && SDIO_INTEN == 0U &&
           !(SDIO_DATACTL & SDIO_DATACTL_DMAEN) &&
           !NVIC_GetEnableIRQ(SDIO_IRQn) && !NVIC_GetPendingIRQ(SDIO_IRQn) &&
           !NVIC_GetActive(SDIO_IRQn);
}
static nx_result_t data_error(const nx_gd32_sdio_t* s, uint32_t status) {
    uint32_t error = status & DATA_ERRORS;
    /* Errata1.7 §2.11.2: multi-line polling treats STBITE as valid only
     * before DTEND. CRC/count/FIFO checks remain independent. */
    if (s->width == 4U && (status & SDIO_STAT_DTEND))
        error &= ~(uint32_t)SDIO_STAT_STBITE;
    return error
               ? ((error & SDIO_STAT_DTTMOUT) ? NX_ERROR_TIMEOUT : NX_ERROR_IO)
               : NX_SUCCESS;
}
/** \brief Finite public deadlines do not acquire an unbounded clock domain. */
static nx_result_t time_left(nx_time_us_t end) {
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    const nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    return nx_deadline_expired(end, now) ? NX_ERROR_TIMEOUT : NX_SUCCESS;
}
/** \brief RM24: two writes need three SDIOCLK plus two PCLK2 cycles.
 * One microsecond exceeds this at the selected 48MHz kernel/16MHz APB2.
 * The iteration cap still terminates if the platform timer stalls.
 */
nx_result_t nx_gd32_sdio_delay(nx_time_us_t end, uint32_t us) {
    nx_time_us_t until;
    const nx_time_us_t begin = nx_time_now_us();
    nx_result_t result = nx_deadline_finite_after(begin, us, &until);
    if (result != NX_SUCCESS)
        return result;
    for (unsigned n = 0U; n < 4096U; ++n) {
        const nx_time_us_t now = nx_time_now_us();
        if (now == NX_DEADLINE_NEVER || now < begin)
            return NX_ERROR_IO;
        if (now >= end)
            return NX_ERROR_TIMEOUT;
        if (now >= until)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
/** \brief Join the write interlock and observe domain loss on every exit. */
static nx_result_t write_settled(nx_gd32_sdio_t* s, nx_time_us_t end) {
    const nx_result_t r = nx_gd32_sdio_delay(end, 1U);
    const bool live = nx_gd32_sdio_transport_live(s);
    return r != NX_SUCCESS ? r : live ? NX_SUCCESS : NX_ERROR_IO;
}
nx_result_t nx_gd32_sdio_command(nx_gd32_sdio_t* s, uint8_t index, uint32_t arg,
                                 uint32_t response, bool ocr, uint32_t words[4],
                                 nx_time_us_t end) {
    nx_result_t result = time_left(end);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_sdio_transport_live(s) || (SDIO_STAT & SDIO_STAT_CMDRUN))
        return NX_ERROR_IO;
    sdio_csm_disable();
    nx_arch_dsb();
    result = write_settled(s, end);
    if (result != NX_SUCCESS)
        return result;
    sdio_flag_clear(COMMAND_FLAGS);
    if (!nx_gd32_sdio_transport_live(s) || (SDIO_STAT & COMMAND_FLAGS) != 0U)
        return NX_ERROR_IO;
    sdio_command_response_config(index, arg, response);
    result = write_settled(s, end);
    if (result != NX_SUCCESS)
        return result;
    s->protocol_started = true;
    sdio_csm_enable();
    nx_arch_dsb();
    result = write_settled(s, end);
    if (result != NX_SUCCESS)
        return result;
    for (uint32_t n = 0U; n < s->config->poll_budget; ++n) {
        result = time_left(end);
        if (result != NX_SUCCESS)
            return result;
        if (!nx_gd32_sdio_transport_live(s))
            return NX_ERROR_IO;
        const uint32_t status = SDIO_STAT;
        if (status & SDIO_STAT_CMDTMOUT)
            return NX_ERROR_TIMEOUT;
        if (!ocr && (status & SDIO_STAT_CCRCERR))
            return NX_ERROR_IO;
        const uint32_t done =
            response == SDIO_RESPONSETYPE_NO
                ? SDIO_STAT_CMDSEND
                : SDIO_STAT_CMDRECV | (ocr ? SDIO_STAT_CCRCERR : 0U);
        if (!(status & done))
            continue;
        if (status & SDIO_STAT_CMDRUN)
            continue;
        if (response == SDIO_RESPONSETYPE_SHORT && !ocr &&
            (SDIO_RSPCMDIDX & 63U) != index)
            return NX_ERROR_IO;
        if (words != NULL) {
            for (uint32_t word = 0U; word < 4U; ++word)
                words[word] = sdio_response_get(word);
        }
        result = time_left(end);
        if (result != NX_SUCCESS)
            return result;
        sdio_flag_clear(COMMAND_FLAGS);
        return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static nx_result_t short_reply(nx_gd32_sdio_t* s, uint8_t cmd, uint32_t arg,
                               uint32_t* value, nx_time_us_t end) {
    uint32_t words[4];
    nx_result_t result = nx_gd32_sdio_command(
        s, cmd, arg, SDIO_RESPONSETYPE_SHORT, false, words, end);
    if (result == NX_SUCCESS)
        *value = words[0];
    return result;
}
static nx_result_t ready_card(nx_gd32_sdio_t* s, uint32_t accepted,
                              unsigned* observed, nx_time_us_t end) {
    for (unsigned n = 0U; n < 2048U; ++n) {
        uint32_t status;
        nx_result_t result =
            short_reply(s, 13U, (uint32_t)s->rca << 16U, &status, end);
        if (result != NX_SUCCESS)
            return result;
        /* RM permits OUT_OF_RANGE only for CMD18 ending at the last card
         * block, including its final STOP/status response. Never grant this
         * exception to writes or an arbitrary earlier read. */
        const uint32_t allowed = s->stop_at_end ? UINT32_C(0x80000000) : 0U;
        if (status & (R1_ERRORS & ~allowed))
            return NX_ERROR_IO;
        const unsigned state = (status >> 9U) & 15U;
        if ((status & R1_READY) && (accepted & (1U << state))) {
            if (state == 4U && (GPIO_ISTAT(GPIOC) & GPIO_PIN_8) == 0U)
                continue;
            if (observed != NULL)
                *observed = state;
            return NX_SUCCESS;
        }
        /* Programming is not an error or a STOP retry. Only explicit stream
         * repair may terminate DATA/RECEIVE states; this observer never replays
         * commands. */
        if (state != 3U && state != 4U && state != 7U)
            return NX_ERROR_IO;
    }
    return NX_ERROR_TIMEOUT;
}
/** \brief The CPU borrow ends on return, independently of retained media state.
 */
static nx_result_t quiesce_host(nx_gd32_sdio_t* s, nx_time_us_t end,
                                bool completed) {
    nx_result_t result = time_left(end);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_sdio_transport_live(s))
        return NX_ERROR_IO;
    sdio_dsm_disable();
    nx_arch_dsb();
    result = write_settled(s, end);
    if (result != NX_SUCCESS)
        return result;
    sdio_csm_disable();
    nx_arch_dsb();
    result = write_settled(s, end);
    if (result != NX_SUCCESS)
        return result;
    unsigned drained = 0U;
    for (uint32_t n = 0U; n < s->config->poll_budget; ++n) {
        result = time_left(end);
        if (result != NX_SUCCESS)
            return result;
        if (!nx_gd32_sdio_transport_live(s))
            return NX_ERROR_IO;
        uint32_t status = SDIO_STAT;
        if (completed) {
            result = data_error(s, status);
            if (result != NX_SUCCESS)
                return result;
            if (status & (SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL))
                return NX_ERROR_IO;
        }
        if (status & SDIO_STAT_RXDTVAL) {
            if (drained++ >= 32U)
                return NX_ERROR_IO;
            (void)sdio_data_read();
            continue;
        }
        if ((status & ACTIVE) == 0U) {
            sdio_flag_clear(UINT32_C(0x7ff));
            nx_arch_dsb();
            if (!nx_gd32_sdio_transport_live(s))
                return NX_ERROR_IO;
            if (SDIO_STAT & (UINT32_C(0x7ff) | ACTIVE | SDIO_STAT_RXDTVAL |
                             SDIO_STAT_TXDTVAL))
                return NX_ERROR_IO;
            result = time_left(end);
            const bool live = nx_gd32_sdio_transport_live(s);
            return result != NX_SUCCESS ? result
                   : live               ? NX_SUCCESS
                                        : NX_ERROR_IO;
        }
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd32_sdio_quiesce(nx_gd32_sdio_t* s, nx_time_us_t end) {
    return quiesce_host(s, end, false);
}
nx_result_t nx_gd32_sdio_finish_data(nx_gd32_sdio_t* s, nx_time_us_t end) {
    return quiesce_host(s, end, true);
}
static void capture(nx_gd32_sdio_t* s) {
    const uint32_t ports[2] = {GPIOC, GPIOD};
    const uint32_t pins[2] = {c_pins(s), GPIO_PIN_2};
    for (unsigned b = 0U; b < 2U; ++b) {
        const uint32_t p = ports[b];
        uint32_t mask = b == 0U ? c_fields(s) : 3U << 4U;
        s->pin_fields[b][0] = GPIO_CTL(p) & mask;
        s->pin_fields[b][1] = GPIO_PUD(p) & mask;
        s->pin_fields[b][2] = GPIO_OSPD(p) & mask;
        s->pin_fields[b][3] = GPIO_OMODE(p) & pins[b];
        mask = b == 0U ? c_afmask(s) : 15U << 8U;
        s->pin_fields[b][4] =
            (b == 0U ? GPIO_AFSEL1(p) : GPIO_AFSEL0(p)) & mask;
    }
    s->effects |= PADS;
    for (unsigned b = 0U; b < 2U; ++b) {
        gpio_af_set(ports[b], GPIO_AF_12, pins[b]);
        gpio_output_options_set(ports[b], GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ,
                                pins[b]);
        gpio_mode_set(ports[b], GPIO_MODE_AF, GPIO_PUPD_NONE, pins[b]);
    }
    nx_arch_dsb();
}
static bool restore(nx_gd32_sdio_t* s) {
    const uint32_t ports[2] = {GPIOC, GPIOD};
    for (unsigned b = 0U; b < 2U; ++b) {
        const uint32_t p = ports[b];
        const uint32_t mask = b == 0U ? c_fields(s) : 3U << 4U;
        const uint32_t omask = b == 0U ? c_pins(s) : GPIO_PIN_2;
        const uint32_t afmask = b == 0U ? c_afmask(s) : 15U << 8U;
        GPIO_CTL(p) = (GPIO_CTL(p) & ~mask) | s->pin_fields[b][0];
        GPIO_PUD(p) = (GPIO_PUD(p) & ~mask) | s->pin_fields[b][1];
        GPIO_OSPD(p) = (GPIO_OSPD(p) & ~mask) | s->pin_fields[b][2];
        GPIO_OMODE(p) = (GPIO_OMODE(p) & ~omask) | s->pin_fields[b][3];
        if (b == 0U)
            GPIO_AFSEL1(p) = (GPIO_AFSEL1(p) & ~afmask) | s->pin_fields[b][4];
        else
            GPIO_AFSEL0(p) = (GPIO_AFSEL0(p) & ~afmask) | s->pin_fields[b][4];
        nx_arch_dsb();
        if ((GPIO_CTL(p) & mask) != s->pin_fields[b][0] ||
            (GPIO_PUD(p) & mask) != s->pin_fields[b][1] ||
            (GPIO_OSPD(p) & mask) != s->pin_fields[b][2] ||
            (GPIO_OMODE(p) & omask) != s->pin_fields[b][3] ||
            ((b == 0U ? GPIO_AFSEL1(p) : GPIO_AFSEL0(p)) & afmask) !=
                s->pin_fields[b][4])
            return false;
    }
    return true;
}
nx_result_t nx_gd32_sdio_prepare(nx_gd32_sdio_t* s,
                                 const nx_gd32_sdio_config_t* c) {
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd32_sdio_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c), _Alignof(nx_gd32_sdio_config_t)) ||
        !nx_gd32_sdio_external(s, sizeof(*s)) ||
        !nx_gd32_sdio_external(c, sizeof(*c)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c, sizeof(*c)) ||
        c->poll_budget < 128U || c->poll_budget > 65535U ||
        !c->stop_timeout_us || !c->max_blocks || c->max_blocks > 32U ||
        (c->bus_width != 1U && c->bus_width != 4U))
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (s->config != NULL || s->effects)
        return NX_ERROR_BUSY;
    if (!nx_gd32_system_ready() || (RCU_AHB1EN & BANKS) != BANKS)
        return NX_ERROR_STATE;
    if ((RCU_APB2EN & RCU_APB2EN_SDIOEN) ||
        (RCU_APB2RST & RCU_APB2RST_SDIORST) ||
        (RCU_AHB1RST & (RCU_AHB1RST_PCRST | RCU_AHB1RST_PDRST)) ||
        foreign_clock() || NVIC_GetEnableIRQ(SDIO_IRQn) ||
        NVIC_GetPendingIRQ(SDIO_IRQn) || NVIC_GetActive(SDIO_IRQn) ||
        ((GPIO_LOCK(GPIOC) & GPIO_LOCK_LKK) &&
         (GPIO_LOCK(GPIOC) &
          (c->bus_width == 4U ? UINT32_C(0x1f00)
                              : GPIO_PIN_8 | GPIO_PIN_12))) ||
        ((GPIO_LOCK(GPIOD) & GPIO_LOCK_LKK) && (GPIO_LOCK(GPIOD) & GPIO_PIN_2)))
        return NX_ERROR_BUSY;
    s->config = c;
    s->width = 1U;
    nx_time_us_t end;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 2000U, &end);
    if (result != NX_SUCCESS)
        return result;
    if (!(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN)) {
        s->effects |= OSCILLATOR;
        if (!(RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF))
            s->effects |= READY_EVENT;
        rcu_osci_on(RCU_IRC48M);
        nx_arch_dsb();
    }
    for (unsigned n = 0U; !(RCU_ADDCTL & RCU_ADDCTL_IRC48MSTB); ++n) {
        if (n >= 4096U)
            return NX_ERROR_TIMEOUT;
        result = time_left(end);
        if (result != NX_SUCCESS)
            return result;
    }
    if (!(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL)) {
        s->effects |= MUX;
        rcu_ck48m_clock_config(RCU_CK48MSRC_IRC48M);
        nx_arch_dsb();
    }
    if ((RCU_ADDCTL & SOURCE) != SOURCE)
        return NX_ERROR_IO;
    s->effects |= HOST_GATE;
    rcu_periph_clock_enable(RCU_SDIO);
    nx_arch_dsb();
    if (!accessible())
        return NX_ERROR_IO;
    if (SDIO_PWRCTL || SDIO_CLKCTL || SDIO_CMDCTL || SDIO_DATACTL ||
        SDIO_INTEN ||
        (SDIO_STAT & (ACTIVE | SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
        return NX_ERROR_BUSY;
    s->effects |= REGISTERS;
    capture(s);
    if (!pads_valid(s))
        return NX_ERROR_IO;
    sdio_clock_config(SDIO_SDIOCLKEDGE_RISING, SDIO_CLOCKBYPASS_DISABLE,
                      SDIO_CLOCKPWRSAVE_DISABLE, 238U);
    result = nx_gd32_sdio_delay(end, 1U);
    if (result != NX_SUCCESS)
        return result;
    sdio_power_state_set(SDIO_POWER_ON);
    nx_arch_dsb();
    sdio_clock_enable();
    nx_arch_dsb();
    result = nx_gd32_sdio_delay(end, 1U);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_sdio_transport_live(s))
        return NX_ERROR_IO;
    s->effects |= CONFIGURED;
    s->state = NX_BLOCK_STOPPED;
    return NX_SUCCESS;
}
static const nx_block_geometry_t* geometry(const void* context) {
    const nx_gd32_sdio_t* s = context;
    return s->geometry.block_count && !s->removed &&
                   (s->state == NX_BLOCK_READY ||
                    s->state == NX_BLOCK_UNCERTAIN)
               ? &s->geometry
               : NULL;
}
static nx_block_state_t state(const void* context) {
    return ((const nx_gd32_sdio_t*)context)->state;
}
static nx_result_t check(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !(s->effects & CONFIGURED))
        return NX_ERROR_STATE;
    if (s->state == NX_BLOCK_ACTIVE)
        return NX_ERROR_BUSY;
    if (s->history_lost)
        return NX_ERROR_IO;
    return time_left(end);
}
static nx_result_t stop_stream(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (!s->stop_pending)
        return NX_SUCCESS;
    uint32_t value;
    nx_result_t r = short_reply(s, 12U, 0U, &value, end);
    const uint32_t allowed = s->stop_at_end ? UINT32_C(0x80000000) : 0U;
    if (r == NX_SUCCESS && (value & (R1_ERRORS & ~allowed)))
        r = NX_ERROR_IO;
    if (r == NX_SUCCESS)
        s->stop_pending = false;
    return r;
}
/** \brief A lost STOP response is repaired by observed state, not a replay. */
static nx_result_t repair_stream(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (!s->stop_pending && !s->transfer_pending)
        return NX_SUCCESS;
    uint32_t value;
    nx_result_t r = short_reply(s, 13U, (uint32_t)s->rca << 16U, &value, end);
    const uint32_t allowed = s->stop_at_end ? UINT32_C(0x80000000) : 0U;
    if (r != NX_SUCCESS)
        return r;
    if (value & (R1_ERRORS & ~allowed))
        return NX_ERROR_IO;
    const unsigned actual = (value >> 9U) & 15U;
    if (actual == 5U || actual == 6U) {
        /* RM24.6.3/4 permits CMD12 to terminate an erroneous data transfer.
         * This never confirms its data or bypasses later host/card draining. */
        s->stop_pending = true;
        return stop_stream(s, end);
    }
    if (actual == 3U || actual == 4U || actual == 7U) {
        s->stop_pending = false;
        return NX_SUCCESS;
    }
    return NX_ERROR_IO;
}
static nx_result_t payload_transfer(nx_gd32_sdio_t* s, uint8_t command_index,
                                    uint32_t argument, void* data,
                                    uint32_t total, uint32_t block_bits,
                                    bool write, bool multiple,
                                    nx_time_us_t end) {
    if (!nx_gd32_sdio_transport_live(s) ||
        (SDIO_STAT & (ACTIVE | SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
        return NX_ERROR_IO;
    sdio_flag_clear(UINT32_C(0x7ff));
    if ((SDIO_STAT & UINT32_C(0x7ff)) != 0U)
        return NX_ERROR_IO;
    sdio_data_config(UINT32_MAX, total, block_bits << 4U);
    nx_result_t r = write_settled(s, end);
    if (r != NX_SUCCESS)
        return r;
    sdio_data_transfer_config(SDIO_TRANSMODE_BLOCK,
                              write ? SDIO_TRANSDIRECTION_TOCARD
                                    : SDIO_TRANSDIRECTION_TOSDIO);
    r = write_settled(s, end);
    if (r != NX_SUCCESS)
        return r;
    if (SDIO_DATALEN != total ||
        (SDIO_DATACTL &
         (SDIO_DATACTL_BLKSZ | SDIO_DATACTL_DATADIR | SDIO_DATACTL_DMAEN |
          SDIO_DATACTL_IOEN | SDIO_DATACTL_DATAEN)) !=
            ((block_bits << 4U) | (write ? 0U : SDIO_DATACTL_DATADIR)))
        return NX_ERROR_IO;
    if (!write) {
        sdio_dsm_enable();
        nx_arch_dsb();
        r = write_settled(s, end);
        if (r != NX_SUCCESS)
            return r;
    }
    s->transfer_pending = true;
    s->stop_pending = multiple;
    uint32_t response;
    r = short_reply(s, command_index, argument, &response, end);
    if (r != NX_SUCCESS)
        return r;
    if (response & R1_ERRORS)
        return NX_ERROR_IO;
    if (write) {
        sdio_dsm_enable();
        nx_arch_dsb();
        r = write_settled(s, end);
        if (r != NX_SUCCESS)
            return r;
    }
    uint32_t copied = 0U;
    uint32_t crc_receipts = 0U;
    const uint32_t block_bytes = UINT32_C(1) << block_bits;
    const uint32_t expected_receipts = total / block_bytes;
    for (uint32_t n = 0U; n < s->config->poll_budget; ++n) {
        r = time_left(end);
        if (r != NX_SUCCESS)
            return r;
        if (!nx_gd32_sdio_transport_live(s))
            return NX_ERROR_IO;
        const uint32_t status = SDIO_STAT;
        r = data_error(s, status);
        if (r != NX_SUCCESS)
            return r;
        if (write && (status & SDIO_STAT_DTEND) && copied != total)
            return NX_ERROR_IO;
        if (status & SDIO_STAT_DTBLKEND) {
            const uint32_t remaining = SDIO_DATACNT;
            if (remaining > total || crc_receipts >= expected_receipts)
                return NX_ERROR_IO;
            if (total - remaining >= (crc_receipts + 1U) * block_bytes) {
                /* One sticky flag is one observed CRC receipt, never all
                 * blocks. Retire it before accepting a subsequent receipt. */
                sdio_flag_clear(SDIO_STAT_DTBLKEND);
                nx_arch_dsb();
                r = write_settled(s, end);
                if (r != NX_SUCCESS)
                    return r;
                const uint32_t after = SDIO_STAT;
                if (after & SDIO_STAT_DTBLKEND)
                    return NX_ERROR_IO;
                r = data_error(s, after);
                if (r != NX_SUCCESS)
                    return r;
                ++crc_receipts;
            }
        }
        if (!write && (status & SDIO_STAT_RXDTVAL)) {
            if (copied >= total)
                return NX_ERROR_IO;
            const uint32_t word = sdio_data_read();
            memcpy((uint8_t*)data + copied, &word, 4U);
            copied += 4U;
            continue;
        }
        if (write && copied < total && (status & SDIO_STAT_TFH)) {
            /* <=8 words per observed half-empty window; never mask a whole
             * sector. The synchronous caller retains its buffer until return.
             */
            nx_arch_irq_state_t saved = nx_arch_irq_save();
            for (unsigned burst = 0U; burst < 8U && copied < total; ++burst) {
                uint32_t word;
                memcpy(&word, (const uint8_t*)data + copied, 4U);
                sdio_data_write(word);
                copied += 4U;
            }
            nx_arch_dsb();
            nx_arch_irq_restore(saved);
            continue;
        }
        if (status & SDIO_STAT_DTEND) {
            if (SDIO_DATACNT != 0U)
                return NX_ERROR_IO;
            if ((status & ACTIVE) || crc_receipts != expected_receipts)
                continue;
            if (copied != total ||
                (status & (SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
                return NX_ERROR_IO;
            r = stop_stream(s, end);
            if (r == NX_SUCCESS)
                r = nx_gd32_sdio_finish_data(s, end);
            if (r == NX_SUCCESS)
                r = ready_card(s, 1U << 4U, NULL, end);
            if (r == NX_SUCCESS && !nx_gd32_sdio_transport_live(s))
                r = NX_ERROR_IO;
            if (r == NX_SUCCESS)
                r = time_left(end);
            if (r == NX_SUCCESS) {
                s->transfer_pending = false;
                s->stop_at_end = false;
            }
            return r;
        }
    }
    return NX_ERROR_TIMEOUT;
}
/** \brief The pending phase survives a posted write or expired settle. */
static nx_result_t switch_width(nx_gd32_sdio_t* s, nx_time_us_t end) {
    s->width_pending = true;
    sdio_bus_mode_set(SDIO_BUSMODE_4BIT);
    nx_arch_dsb();
    nx_result_t r = nx_gd32_sdio_delay(end, 1U);
    if (!accessible()) {
        s->history_lost = true;
        return r != NX_SUCCESS ? r : NX_ERROR_IO;
    }
    const uint32_t actual = SDIO_CLKCTL & SDIO_CLKCTL_BUSMODE;
    if (actual == 0U || actual == SDIO_BUSMODE_4BIT)
        s->width = actual == 0U ? 1U : 4U;
    else
        return r != NX_SUCCESS ? r : NX_ERROR_IO;
    if (r != NX_SUCCESS)
        return r;
    if (s->width != 4U || !nx_gd32_sdio_transport_live(s))
        return NX_ERROR_IO;
    r = time_left(end);
    if (r == NX_SUCCESS)
        s->width_pending = false;
    return r;
}
static nx_result_t repair_width(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (!s->width_pending)
        return NX_SUCCESS;
    if (!accessible()) {
        s->history_lost = true;
        return NX_ERROR_IO;
    }
    /* Only this attempted ACMD6+host transition grants the observation.
     * Record an actual1/4-bit state, then require all other owner facts before
     * explicitly completing the selected4-bit write. No geometry is created. */
    const uint32_t actual = SDIO_CLKCTL & SDIO_CLKCTL_BUSMODE;
    if (actual != 0U && actual != SDIO_BUSMODE_4BIT)
        return NX_ERROR_IO;
    s->width = actual == 0U ? 1U : 4U;
    if (!nx_gd32_sdio_transport_live(s) ||
        (SDIO_STAT & (ACTIVE | SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)) ||
        (SDIO_DATACTL & SDIO_DATACTL_DATAEN))
        return NX_ERROR_IO;
    return switch_width(s, end);
}
static nx_result_t select_width(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (s->config->bus_width == 1U)
        return NX_SUCCESS;
    uint32_t response;
    nx_result_t r =
        short_reply(s, 55U, (uint32_t)s->rca << 16U, &response, end);
    if (r != NX_SUCCESS)
        return r;
    if ((response & (R1_ERRORS | 32U)) != 32U)
        return NX_ERROR_UNSUPPORTED;
    uint32_t scr[2];
    r = payload_transfer(s, 51U, 0U, scr, sizeof(scr), 3U, false, false, end);
    if (r != NX_SUCCESS)
        return r;
    /* Locked3.3.3 official sdcard.c reverses rawFIFOword0 intoSCR highword.
     * Its SD_BUS_WIDTHS bit18 is raw bit10; no short-tail packing is inferred.
     */
    const uint32_t widths = (scr[0] >> 8U) & 15U;
    if ((scr[0] & 0xf0U) != 0U || (widths & 5U) != 5U)
        return NX_ERROR_UNSUPPORTED;
    r = short_reply(s, 55U, (uint32_t)s->rca << 16U, &response, end);
    if (r != NX_SUCCESS)
        return r;
    if ((response & (R1_ERRORS | 32U)) != 32U)
        return NX_ERROR_UNSUPPORTED;
    r = short_reply(s, 6U, 2U, &response, end);
    if (r != NX_SUCCESS)
        return r;
    if (response & R1_ERRORS)
        return NX_ERROR_IO;
    return switch_width(s, end);
}
static nx_result_t identify(nx_gd32_sdio_t* s, nx_time_us_t end) {
    nx_result_t result = nx_gd32_sdio_delay(end, 1000U);
    if (result != NX_SUCCESS)
        return result;
    result =
        nx_gd32_sdio_command(s, 0U, 0U, SDIO_RESPONSETYPE_NO, false, NULL, end);
    uint32_t value, words[4];
    if (result == NX_SUCCESS && s->width != 1U) {
        sdio_bus_mode_set(SDIO_BUSMODE_1BIT);
        nx_arch_dsb();
        result = nx_gd32_sdio_delay(end, 1U);
        if (result == NX_SUCCESS && (SDIO_CLKCTL & SDIO_CLKCTL_BUSMODE))
            result = NX_ERROR_IO;
        if (result == NX_SUCCESS)
            s->width = 1U;
    }
    if (result == NX_SUCCESS)
        result = short_reply(s, 8U, 0x1aaU, &value, end);
    if (result != NX_SUCCESS)
        return result;
    if (value != 0x1aaU)
        return NX_ERROR_UNSUPPORTED;
    for (unsigned n = 0U; n < 4096U; ++n) {
        result = short_reply(s, 55U, 0U, &value, end);
        if (result != NX_SUCCESS)
            return result;
        if ((value & (R1_ERRORS | 32U)) != 32U)
            return NX_ERROR_UNSUPPORTED;
        result =
            nx_gd32_sdio_command(s, 41U, OCR_VOLTAGE | (1U << 30U),
                                 SDIO_RESPONSETYPE_SHORT, true, words, end);
        if (result != NX_SUCCESS)
            return result;
        if (words[0] & (1U << 31U)) {
            if (!(words[0] & (1U << 30U)) || !(words[0] & OCR_VOLTAGE) ||
                (words[0] & (1U << 24U)))
                return NX_ERROR_UNSUPPORTED;
            break;
        }
        if (n == 4095U)
            return NX_ERROR_TIMEOUT;
    }
    result = nx_gd32_sdio_command(s, 2U, 0U, SDIO_RESPONSETYPE_LONG, false,
                                  words, end);
    if (result == NX_SUCCESS)
        result = short_reply(s, 3U, 0U, &value, end);
    if (result != NX_SUCCESS)
        return result;
    if (!(value >> 16U) || (value & 0xe000U))
        return NX_ERROR_IO;
    s->rca = (uint16_t)(value >> 16U);
    result = nx_gd32_sdio_command(s, 9U, (uint32_t)s->rca << 16U,
                                  SDIO_RESPONSETYPE_LONG, false, words, end);
    if (result != NX_SUCCESS)
        return result;
    if ((words[0] >> 30U) != 1U || ((words[1] >> 16U) & 15U) != 9U)
        return NX_ERROR_UNSUPPORTED;
    const uint32_t size = ((words[1] & 63U) << 16U) | (words[2] >> 16U);
    const bool writable = s->config->writable && (words[1] & (1U << 24U)) &&
                          !(words[3] & UINT32_C(0x3000));
    result = short_reply(s, 7U, (uint32_t)s->rca << 16U, &value, end);
    if (result != NX_SUCCESS)
        return result;
    if (value & R1_ERRORS)
        return NX_ERROR_IO;
    result = ready_card(s, 1U << 4U, NULL, end);
    if (result == NX_SUCCESS)
        result = select_width(s, end);
    if (result == NX_SUCCESS)
        s->geometry =
            (nx_block_geometry_t){.block_count = ((uint64_t)size + 1U) * 1024U,
                                  .block_bytes = 512U,
                                  .buffer_alignment = 4U,
                                  .writable = writable};
    return result;
}
#ifdef NX_GD32_SDIO_MMC
#define MMC_ACCESS_MASK UINT32_C(0x60000000)
#define MMC_SECTOR_MODE UINT32_C(0x40000000)
#define MMC_RCA         UINT32_C(0x00010000)

static nx_result_t mmc_ready(nx_gd32_sdio_t* s, nx_time_us_t end) {
    uint32_t words[4];
    for (unsigned n = 0U; n < 4096U; ++n) {
        const nx_result_t result =
            nx_gd32_sdio_command(s, 1U, MMC_SECTOR_MODE | OCR_VOLTAGE,
                                 SDIO_RESPONSETYPE_SHORT, true, words, end);
        if (result != NX_SUCCESS)
            return result;
        if ((words[0] & UINT32_C(0x80000000)) != 0U)
            return (words[0] & MMC_ACCESS_MASK) == MMC_SECTOR_MODE &&
                           (words[0] & OCR_VOLTAGE) != 0U
                       ? NX_SUCCESS
                       : NX_ERROR_UNSUPPORTED;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t mmc_addressed(nx_gd32_sdio_t* s, uint8_t command,
                                 nx_time_us_t end) {
    uint32_t status;
    const nx_result_t result = short_reply(s, command, MMC_RCA, &status, end);
    if (result != NX_SUCCESS)
        return result;
    return (status & R1_ERRORS) == 0U ? NX_SUCCESS : NX_ERROR_IO;
}

static nx_result_t identify_mmc(nx_gd32_sdio_t* s, nx_time_us_t end) {
    if (s->config->bus_width != 1U || s->config->max_blocks != 1U ||
        s->config->writable || s->width != 1U)
        return NX_ERROR_UNSUPPORTED;
    nx_result_t result = nx_gd32_sdio_delay(end, 1000U);
    if (result == NX_SUCCESS)
        result = nx_gd32_sdio_command(s, 0U, 0U, SDIO_RESPONSETYPE_NO, false,
                                      NULL, end);
    if (result == NX_SUCCESS)
        result = mmc_ready(s, end);
    uint32_t words[4];
    if (result == NX_SUCCESS)
        result = nx_gd32_sdio_command(s, 2U, 0U, SDIO_RESPONSETYPE_LONG, false,
                                      words, end);
    if (result == NX_SUCCESS)
        result = mmc_addressed(s, 3U, end);
    if (result != NX_SUCCESS)
        return result;
    /* MMC SET_RELATIVE_ADDR is R1 and uses the host's assigned address. */
    s->rca = 1U;
    result = nx_gd32_sdio_command(s, 9U, MMC_RCA, SDIO_RESPONSETYPE_LONG, false,
                                  words, end);
    if (result != NX_SUCCESS)
        return result;
    const uint32_t csd_structure = words[0] >> 30U;
    if (csd_structure < 2U || ((words[0] >> 26U) & 15U) != 4U ||
        ((words[1] >> 16U) & 15U) != 9U)
        return NX_ERROR_UNSUPPORTED;
    result = mmc_addressed(s, 7U, end);
    if (result == NX_SUCCESS)
        result = ready_card(s, 1U << 4U, NULL, end);
    if (result != NX_SUCCESS)
        return result;

    /* MMC SEND_EXT_CSD delivers a 512-byte data block, including its CRC.
     * The FIFO path combines bytes in their wire order on this Cortex-M4. */
    uint8_t extended[512];
    result = payload_transfer(s, 8U, 0U, extended, sizeof(extended), 9U, false,
                              false, end);
    if (result != NX_SUCCESS)
        return result;
    const uint32_t sectors =
        (uint32_t)extended[212] | ((uint32_t)extended[213] << 8U) |
        ((uint32_t)extended[214] << 16U) | ((uint32_t)extended[215] << 24U);
    /* Through 2 GiB, MMC 4.2 uses byte addressing despite a sector OCR claim.
     */
    if (extended[192] != 2U || (csd_structure == 3U && extended[194] != 2U) ||
        sectors <= UINT32_C(0x00400000))
        return NX_ERROR_UNSUPPORTED;
    s->geometry = (nx_block_geometry_t){.block_count = sectors,
                                        .block_bytes = sizeof(extended),
                                        .buffer_alignment = 4U,
                                        .writable = false};
    return NX_SUCCESS;
}
#endif

typedef nx_result_t (*identify_card_t)(nx_gd32_sdio_t*, nx_time_us_t);

static nx_result_t activate_card(void* context, nx_time_us_t end,
                                 identify_card_t identify_media) {
    nx_gd32_sdio_t* s = context;
    nx_result_t result = check(s, end);
    if (result != NX_SUCCESS)
        return result;
    if (s->state != NX_BLOCK_STOPPED || s->removed)
        return NX_ERROR_STATE;
    s->geometry.block_count = 0U;
    s->transfer_pending = s->stop_pending = s->stop_at_end = false;
    s->state = NX_BLOCK_ACTIVE;
    result = identify_media(s, end);
    s->state = result == NX_SUCCESS ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    return result;
}
static nx_result_t activate(void* context, nx_time_us_t end) {
    return activate_card(context, end, identify);
}

#ifdef NX_GD32_SDIO_MMC
static nx_result_t activate_mmc(void* context, nx_time_us_t end) {
    return activate_card(context, end, identify_mmc);
}
#endif

static bool buffer_valid(nx_gd32_sdio_t* s, void* data, size_t bytes) {
    if (bytes < 512U || !nx_io_dispatch_span(data, bytes, 4U) ||
        !nx_gd32_sdio_external(data, bytes) ||
        nx_io_dispatch_overlap(data, bytes, s, sizeof(*s)) ||
        nx_io_dispatch_overlap(data, bytes, s->config, sizeof(*s->config)))
        return false;
#if !defined(NEXUS_CMSIS_HOST_MODEL)
    return (uintptr_t)data >= 0x20000000U && (uintptr_t)data <= 0x20030000U &&
           bytes <= 0x20030000U - (uintptr_t)data;
#else
    return true;
#endif
}
static nx_block_io_result_t memory_transfer(void* context, uint64_t first,
                                            void* data, size_t bytes,
                                            uint32_t count, nx_time_us_t end,
                                            bool write) {
    nx_gd32_sdio_t* s = context;
    if (!s->config || !count || count > s->config->max_blocks || count > 32U ||
        first > UINT32_MAX || bytes < (size_t)count * 512U ||
        !buffer_valid(s, data, bytes))
        return (nx_block_io_result_t){NX_ERROR_INVALID, 0U};
    nx_result_t result = check(s, end);
    if (result != NX_SUCCESS)
        return (nx_block_io_result_t){result, 0U};
    if (s->state != NX_BLOCK_READY || s->removed)
        return (nx_block_io_result_t){NX_ERROR_STATE, 0U};
    if (write && (!s->config->writable || !s->geometry.writable))
        return (nx_block_io_result_t){NX_ERROR_PERMISSION, 0U};
    if (first >= s->geometry.block_count ||
        count > s->geometry.block_count - first)
        return (nx_block_io_result_t){NX_ERROR_INVALID, 0U};
    s->state = NX_BLOCK_ACTIVE;
    s->stop_at_end =
        !write && count > 1U && first + count == s->geometry.block_count;
    result = payload_transfer(s,
                              (uint8_t)(write ? (count == 1U ? 24U : 25U)
                                              : (count == 1U ? 17U : 18U)),
                              (uint32_t)first, data, count * 512U, 9U, write,
                              count > 1U, end);
    s->state = result == NX_SUCCESS ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    /* Until final CRC/STOP/readiness, no prefix is published. A failed write
     * may have changed media even though zero blocks are confirmed here. */
    return (nx_block_io_result_t){result, result == NX_SUCCESS ? count : 0U};
}
static nx_block_io_result_t read_sector(void* context, uint64_t first,
                                        void* data, size_t bytes,
                                        uint32_t count, nx_time_us_t end) {
    return memory_transfer(context, first, data, bytes, count, end, false);
}
static nx_block_io_result_t write_sector(void* context, uint64_t first,
                                         const void* data, size_t bytes,
                                         uint32_t count, nx_time_us_t end) {
    return memory_transfer(context, first, (void*)data, bytes, count, end,
                           true);
}
static nx_result_t sync(void* context, nx_time_us_t end) {
    nx_gd32_sdio_t* s = context;
    nx_result_t result = check(s, end);
    if (result != NX_SUCCESS)
        return result;
    if (!s->geometry.block_count || !s->rca || s->removed ||
        s->state == NX_BLOCK_STOPPED)
        return NX_ERROR_STATE;
    s->state = NX_BLOCK_ACTIVE;
    result = repair_stream(s, end);
    if (result == NX_SUCCESS)
        result = nx_gd32_sdio_quiesce(s, end);
    if (result == NX_SUCCESS)
        result = ready_card(s, 1U << 4U, NULL, end);
    if (result == NX_SUCCESS) {
        s->transfer_pending = false;
        s->stop_at_end = false;
    }
    s->state = result == NX_SUCCESS ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    return result;
}
static nx_result_t stop(void* context, nx_time_us_t end) {
    nx_gd32_sdio_t* s = context;
    nx_result_t result = check(s, end);
    if (result != NX_SUCCESS)
        return result;
    if (s->state == NX_BLOCK_STOPPED && !s->protocol_started) {
        s->removed = false;
        return NX_SUCCESS;
    }
    s->state = NX_BLOCK_ACTIVE;
    result = repair_width(s, end);
    if (result == NX_SUCCESS && !s->removed && s->rca)
        result = repair_stream(s, end);
    if (result == NX_SUCCESS)
        result = nx_gd32_sdio_quiesce(s, end);
    if (result == NX_SUCCESS && !s->removed && s->rca) {
        unsigned actual;
        result = ready_card(s, (1U << 3U) | (1U << 4U), &actual, end);
        if (result == NX_SUCCESS && actual == 4U) {
            result = nx_gd32_sdio_command(s, 7U, 0U, SDIO_RESPONSETYPE_NO,
                                          false, NULL, end);
            if (result == NX_SUCCESS)
                result = ready_card(s, 1U << 3U, NULL, end);
        }
    }
    if (result == NX_SUCCESS) {
        s->rca = 0U;
        s->geometry.block_count = 0U;
        s->protocol_started = false;
        s->transfer_pending = s->stop_pending = s->stop_at_end = false;
        s->removed = false;
        s->state = NX_BLOCK_STOPPED;
    } else
        s->state = NX_BLOCK_UNCERTAIN;
    return result;
}
static nx_result_t removed(void* context) {
    nx_gd32_sdio_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !(s->effects & CONFIGURED))
        return NX_ERROR_STATE;
    if (s->state == NX_BLOCK_ACTIVE)
        return NX_ERROR_BUSY;
    s->removed = true;
    s->geometry.block_count = 0U;
    s->state = NX_BLOCK_UNCERTAIN;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_sdio_close(nx_gd32_sdio_t* s) {
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd32_sdio_t)) ||
        !nx_gd32_sdio_external(s, sizeof(*s)))
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config)
        return NX_SUCCESS;
    if (s->history_lost)
        return NX_ERROR_IO;
    nx_time_us_t end;
    nx_result_t result = nx_deadline_finite_after(
        nx_time_now_us(), s->config->stop_timeout_us, &end);
    if (result != NX_SUCCESS)
        return result;
    if (s->effects & CONFIGURED) {
        result = stop(s, end);
        if (result != NX_SUCCESS)
            return result;
        result = nx_gd32_sdio_quiesce(s, end);
        if (result != NX_SUCCESS)
            return result;
        /* No card/session publisher remains. Retry now follows the cold
         * register receipt, even if a later clock-disable readback fails. */
        s->effects &= (uint16_t)~CONFIGURED;
    }
    if (s->effects & REGISTERS) {
        if (!accessible() || (RCU_ADDCTL & SOURCE) != SOURCE)
            return NX_ERROR_IO;
        if (SDIO_INTEN || NVIC_GetEnableIRQ(SDIO_IRQn) ||
            NVIC_GetPendingIRQ(SDIO_IRQn) || NVIC_GetActive(SDIO_IRQn) ||
            (SDIO_STAT & (ACTIVE | SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
            return NX_ERROR_BUSY;
        SDIO_CMDCTL = 0U;
        result = nx_gd32_sdio_delay(end, 1U);
        if (result != NX_SUCCESS)
            return result;
        SDIO_DATACTL = 0U;
        result = nx_gd32_sdio_delay(end, 1U);
        if (result != NX_SUCCESS)
            return result;
        SDIO_CLKCTL = 0U;
        result = nx_gd32_sdio_delay(end, 1U);
        if (result != NX_SUCCESS)
            return result;
        sdio_power_state_set(SDIO_POWER_OFF);
        SDIO_DATATO = 0U;
        SDIO_DATALEN = 0U;
        sdio_flag_clear(UINT32_C(0x7ff));
        nx_arch_dsb();
        if (SDIO_CMDCTL || SDIO_DATACTL || SDIO_CLKCTL || SDIO_PWRCTL ||
            SDIO_DATATO || SDIO_DATALEN ||
            (SDIO_STAT & (UINT32_C(0x7ff) | ACTIVE | SDIO_STAT_RXDTVAL |
                          SDIO_STAT_TXDTVAL)))
            return NX_ERROR_IO;
        s->effects &= (uint16_t)~REGISTERS;
    }
    if (s->effects & PADS) {
        if ((RCU_AHB1EN & BANKS) != BANKS ||
            (RCU_AHB1RST & (RCU_AHB1RST_PCRST | RCU_AHB1RST_PDRST)) ||
            !restore(s))
            return NX_ERROR_IO;
        s->effects &= (uint16_t)~PADS;
    }
    if (s->effects & HOST_GATE) {
        /* Reaching here proves there is no retained owned register phase.
         * A gate-enable write may never have taken effect; no gated MMIO is
         * needed to give that already-closed entry gate back. */
        if (RCU_APB2EN & RCU_APB2EN_SDIOEN) {
            if (!accessible())
                return NX_ERROR_IO;
            if ((SDIO_STAT &
                 (ACTIVE | SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)) ||
                SDIO_CMDCTL || SDIO_DATACTL || SDIO_CLKCTL || SDIO_PWRCTL ||
                SDIO_INTEN)
                return NX_ERROR_BUSY;
            rcu_periph_clock_disable(RCU_SDIO);
            nx_arch_dsb();
            if (RCU_APB2EN & RCU_APB2EN_SDIOEN)
                return NX_ERROR_IO;
        }
        s->effects &= (uint16_t)~HOST_GATE;
    }
    if ((s->effects & (MUX | OSCILLATOR)) && foreign_clock())
        return NX_ERROR_BUSY;
    if (s->effects & MUX) {
        rcu_ck48m_clock_config(RCU_CK48MSRC_PLL48M);
        nx_arch_dsb();
        if (RCU_ADDCTL & RCU_ADDCTL_CK48MSEL)
            return NX_ERROR_IO;
        s->effects &= (uint16_t)~MUX;
    }
    if (s->effects & OSCILLATOR) {
        rcu_osci_off(RCU_IRC48M);
        nx_arch_dsb();
        if (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN)
            return NX_ERROR_IO;
        if (s->effects & READY_EVENT) {
            rcu_interrupt_flag_clear(RCU_INT_FLAG_IRC48MSTB_CLR);
            nx_arch_dsb();
            if (RCU_ADDINT & RCU_ADDINT_IRC48MSTBIF)
                return NX_ERROR_IO;
            s->effects &= (uint16_t)~READY_EVENT;
        }
        s->effects &= (uint16_t)~OSCILLATOR;
    }
    s->config = NULL;
    s->state = NX_BLOCK_UNAVAILABLE;
    return NX_SUCCESS;
}
const nx_block_ops_t nx_gd32_sdio_ops = {.geometry = geometry,
                                         .state = state,
                                         .activate = activate,
                                         .read = read_sector,
                                         .sync = sync,
                                         .stop = stop,
                                         .media_removed = removed};

const nx_block_ops_t nx_gd32_sdio_rw_ops = {.geometry = geometry,
                                            .state = state,
                                            .activate = activate,
                                            .read = read_sector,
                                            .write = write_sector,
                                            .sync = sync,
                                            .stop = stop,
                                            .media_removed = removed};

#ifdef NX_GD32_SDIO_MMC
const nx_block_ops_t nx_gd32_sdio_mmc_ops = {.geometry = geometry,
                                             .state = state,
                                             .activate = activate_mmc,
                                             .read = read_sector,
                                             .stop = stop};
#endif
