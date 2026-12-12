/**
 * \file host.c
 * \brief GD32F470 USBFS/USBHS powered fixed-host PIO control pipe and port
 * reset \author Nexus Team \version 1.0.0 \date 2026-12-01 \copyright Copyright
 * (c) 2026 Nexus Team
 */
#include "host.h"
#include "drv_usb_regs.h"
#include "gd32f4xx_provider.h"
#include <stddef.h>
#ifndef NX_GD32_USBHS_BASE
#define NX_GD32_USBHS_BASE USBHS_BASE
#endif
#ifndef NX_USB_IRQ_ENABLE
#define NX_USB_IRQ_ENABLE(base, irq, priority, bits) NVIC_EnableIRQ(irq)
#define NX_USB_IRQ_DISABLE(base, irq)                NVIC_DisableIRQ(irq)
#define NX_USB_IRQ_ENABLED(base, irq)                NVIC_GetEnableIRQ(irq)
#endif
#define G(reg) ((uint32_t)offsetof(usb_gr, reg))
#define H(reg) ((uint32_t)(USB_REG_OFFSET_HOST + offsetof(usb_hr, reg)))
#define CH(i, reg)                                                             \
    ((uint32_t)(USB_REG_OFFSET_CH_INOUT +                                      \
                (uint32_t)USB_REG_OFFSET_CH * (uint32_t)(i) +                  \
                offsetof(usb_pr, reg)))
#define PORT 0x440U
static uintptr_t core_base(const nx_gd32_usb_host_t* h) {
    return h->io.core == NX_USB_CORE_FS ? USBFS_BASE : NX_GD32_USBHS_BASE;
}
static IRQn_Type core_irq(const nx_gd32_usb_host_t* h) {
    return h->io.core == NX_USB_CORE_FS ? USBFS_IRQn : USBHS_IRQn;
}
static rcu_periph_enum core_gate(uint8_t core) {
    return core == NX_USB_CORE_FS ? RCU_USBFS : RCU_USBHS;
}
static bool core_enabled(uint8_t core) {
    return core == NX_USB_CORE_FS ? (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) != 0
                                  : (RCU_AHB1EN & RCU_AHB1EN_USBHSEN) != 0;
}
/* Every access checks the independent RCU gates. A host-only access also
 * checks COPM before reaching the host register bank or data FIFO. */
static bool can_access(nx_gd32_usb_host_t* h, uint32_t offset) {
    if (!nx_gd32_otg_gates(h->io.core))
        return false;
    return offset < USB_REG_OFFSET_HOST ||
           ((NX_USB_READ(core_base(h), G(GINTF)) & GINTF_COPM) &&
            nx_gd32_otg_gates(h->io.core));
}
static uint32_t reg_read(nx_gd32_usb_host_t* h, uint32_t offset) {
    if (!can_access(h, offset)) {
        h->access_failed = true;
        return 0;
    }
    uint32_t v = NX_USB_READ(core_base(h), offset);
    if (!nx_gd32_otg_gates(h->io.core)) {
        h->access_failed = true;
        return 0;
    }
    return v;
}
static void reg_write(nx_gd32_usb_host_t* h, uint32_t offset, uint32_t value) {
    if (!can_access(h, offset)) {
        h->access_failed = true;
        return;
    }
    NX_USB_WRITE(core_base(h), offset, value);
    if (!nx_gd32_otg_gates(h->io.core))
        h->access_failed = true;
}
#define READ(offset)         reg_read(h, offset)
#define WRITE(offset, value) reg_write(h, offset, value)
#define ERRORS                                                                 \
    (HCHINTF_NYET | HCHINTF_NAK | HCHINTF_STALL | HCHINTF_DTER |               \
     HCHINTF_REQOVR | HCHINTF_BBER | HCHINTF_USBER | HCHINTF_DMAER)
#define CHANNEL_FLAGS (ERRORS | HCHINTF_TF | HCHINTF_CH)
#define PORT_CHANGES  (HPCS_PCD | HPCS_PEDC)
#define PORT_WRITABLE (HPCS_PP | HPCS_PSP | HPCS_PRST | HPCS_PREM)
_Static_assert(USBFS_REG_BASE == 0x50000000U && USBFS_MAX_CHANNEL_COUNT == 8 &&
                   USBFS_MAX_FIFO_WORDLEN == 320 && USBFS_IRQn == 67 &&
                   USBFS_WKUP_IRQn == 42 && USBHS_REG_BASE == 0x40040000U &&
                   USBHS_MAX_CHANNEL_COUNT == 12 &&
                   USBHS_MAX_FIFO_WORDLEN == 1280 &&
                   USB_REG_OFFSET_HOST == 0x400U &&
                   USB_REG_OFFSET_CH_INOUT == 0x500U &&
                   USB_REG_OFFSET_CH == 32U && HACHINTEN_CINTEN == 0xfffU,
               "GD32F470 host register geometry");
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static uint8_t channel(const nx_gd32_usb_host_t* h, uint8_t id) {
    return h->config->pipe_channels ? h->config->pipe_channels[id] : id;
}
static bool clocked(const nx_gd32_usb_host_t* h) {
    return h->config && nx_gd32_otg_gates(h->io.core) &&
           nx_gd32_otg_clock_ok(h->io.core);
}
static bool host_mode(nx_gd32_usb_host_t* h) {
    return clocked(h) && (READ(G(GINTF)) & GINTF_COPM) &&
           nx_gd32_otg_gates(h->io.core);
}
static bool power_gpio(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PDEN) && !(RCU_AHB1RST & RCU_AHB1RST_PDRST);
}
#ifndef NX_GD32_HOST_POWER_LEVELS
#define NX_GD32_HOST_POWER_LEVELS() GPIO_ISTAT(GPIOD)
#endif
#define POWER_READABLE (1U << 16)
static uint32_t power_sample(const nx_gd32_usb_host_t* h) {
    if (!power_gpio())
        return 0;
    if (h->io.core == NX_USB_CORE_FS &&
        ((GPIO_CTL(GPIOD) | GPIO_PUD(GPIOD)) & 0xfcU))
        return 0;
    uint32_t sample = NX_GD32_HOST_POWER_LEVELS();
    return power_gpio() ? POWER_READABLE | (sample & 15U) : 0U;
}
static void field(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
/* The software FS circuit reads two independent levels on connector VBUS.
 * An intermediate voltage is neither a good 5 V source nor a discharged port.
 */
static uint32_t power_fields(const nx_gd32_usb_host_t* h) {
    return h->io.core == NX_USB_CORE_FS ? 255U : 63U;
}
static bool low_vbus(const nx_gd32_usb_host_t* h, uint32_t sample) {
    uint32_t mask = POWER_READABLE | GPIO_PIN_2;
    uint32_t desired = POWER_READABLE;
    if (h->io.core == NX_USB_CORE_FS) {
        mask |= GPIO_PIN_3;
        desired |= GPIO_PIN_3;
    }
    return (sample & mask) == desired;
}
static bool discharged(const nx_gd32_usb_host_t* h) {
    return low_vbus(h, power_sample(h));
}
static bool may_source(const nx_gd32_usb_host_t* h) {
    uint32_t sample = power_sample(h);
    return (sample & GPIO_PIN_1) && low_vbus(h, sample);
}
static bool power_good(const nx_gd32_usb_host_t* h, uint32_t sample) {
    uint32_t good = POWER_READABLE | GPIO_PIN_1 | GPIO_PIN_2;
    uint32_t mask = good | (h->io.core == NX_USB_CORE_FS ? GPIO_PIN_3 : 0U);
    return (sample & mask) == good;
}
static bool power_locked(const nx_gd32_usb_host_t* h) {
    return (GPIO_LOCK(GPIOD) & GPIO_LOCK_LKK) &&
           (GPIO_LOCK(GPIOD) & (h->io.core == NX_USB_CORE_FS ? 15U : 7U));
}
static nx_result_t power_claim(nx_gd32_usb_host_t* h) {
    if (RCU_AHB1RST & RCU_AHB1RST_PDRST)
        return NX_ERROR_BUSY;
    h->power_gpio_gate = !(RCU_AHB1EN & RCU_AHB1EN_PDEN);
    rcu_periph_clock_enable(RCU_GPIOD);
    nx_arch_dsb();
    if (!power_gpio() || power_locked(h) || (GPIO_OCTL(GPIOD) & GPIO_PIN_0))
        return NX_ERROR_BUSY;
    h->saved_power_mode = GPIO_CTL(GPIOD) & power_fields(h);
    h->saved_power_pull = GPIO_PUD(GPIOD) & power_fields(h);
    h->saved_power_type = GPIO_OMODE(GPIOD) & 1U;
    h->saved_power_speed = GPIO_OSPD(GPIOD) & 3U;
    h->saved_power_latch = GPIO_OCTL(GPIOD) & 1U;
    if (!power_gpio() || (h->io.core == NX_USB_CORE_FS &&
                          (h->saved_power_mode > 1U || h->saved_power_pull ||
                           h->saved_power_latch)))
        return NX_ERROR_BUSY;
    h->power_pins = true;
    field(&GPIO_CTL(GPIOD), power_fields(h), 0);
    field(&GPIO_PUD(GPIOD), power_fields(h), 0);
    field(&GPIO_OMODE(GPIOD), 1U, 0);
    field(&GPIO_OSPD(GPIOD), 3U, 0);
    field(&GPIO_CTL(GPIOD), power_fields(h), 1U);
    nx_arch_dsb();
    return (GPIO_CTL(GPIOD) & power_fields(h)) == 1U &&
                   !(GPIO_PUD(GPIOD) & power_fields(h)) &&
                   !(GPIO_OMODE(GPIOD) & 1U) && !(GPIO_OSPD(GPIOD) & 3U)
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
static nx_result_t source(nx_gd32_usb_host_t* h, bool on) {
    if (!h->power_pins || !power_gpio())
        return NX_ERROR_BUSY;
    /* Removing EN remains possible if a diagnostic input has been changed.
     * Such an input cannot establish safe discharge or complete handover. */
    if (on) {
        if (power_locked(h) || (GPIO_CTL(GPIOD) & power_fields(h)) != 1U ||
            (GPIO_PUD(GPIOD) & power_fields(h)) || (GPIO_OMODE(GPIOD) & 1U) ||
            !may_source(h))
            return NX_ERROR_BUSY;
        h->power_on = true;
        h->ever_powered = true;
    }
    field(&GPIO_OCTL(GPIOD), 1U, on ? 1U : 0U);
    nx_arch_dsb();
    if (!power_gpio() || (GPIO_OCTL(GPIOD) & 1U) != (on ? 1U : 0U) ||
        !power_gpio())
        return NX_ERROR_BUSY;
    if (!on && discharged(h))
        h->power_on = false;
    return !on && h->power_on ? NX_ERROR_BUSY : NX_SUCCESS;
}
static nx_result_t power_release(nx_gd32_usb_host_t* h) {
    if (h->power_on) {
        nx_result_t r = source(h, false);
        if (r != NX_SUCCESS)
            return r;
    }
    if (h->power_pins) {
        if (!power_gpio() || power_locked(h) ||
            (h->ever_powered && !discharged(h)))
            return NX_ERROR_BUSY;
        field(&GPIO_CTL(GPIOD), power_fields(h), 0);
        field(&GPIO_OCTL(GPIOD), 1U, h->saved_power_latch);
        field(&GPIO_PUD(GPIOD), power_fields(h), h->saved_power_pull);
        field(&GPIO_OMODE(GPIOD), 1U, h->saved_power_type);
        field(&GPIO_OSPD(GPIOD), 3U, h->saved_power_speed);
        field(&GPIO_CTL(GPIOD), power_fields(h), h->saved_power_mode);
        nx_arch_dsb();
        if ((GPIO_CTL(GPIOD) & power_fields(h)) != h->saved_power_mode ||
            (GPIO_OCTL(GPIOD) & 1U) != h->saved_power_latch ||
            (GPIO_PUD(GPIOD) & power_fields(h)) != h->saved_power_pull ||
            (GPIO_OMODE(GPIOD) & 1U) != h->saved_power_type ||
            (GPIO_OSPD(GPIOD) & 3U) != h->saved_power_speed || !power_gpio() ||
            (h->ever_powered && !discharged(h)))
            return NX_ERROR_BUSY;
        h->power_pins = false;
    }
    if (h->power_gpio_gate) {
        if ((RCU_AHB1RST & RCU_AHB1RST_PDRST) ||
            (h->ever_powered && !discharged(h)))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_GPIOD);
        nx_arch_dsb();
        if (RCU_AHB1EN & RCU_AHB1EN_PDEN)
            return NX_ERROR_BUSY;
        h->power_gpio_gate = false;
    }
    return NX_SUCCESS;
}
static bool raw_bits(nx_gd32_usb_host_t* h, uint32_t offset, uint32_t mask,
                     uint32_t desired) {
    for (unsigned i = 0; i < 512; i++) {
        if (!clocked(h))
            return false;
        uint32_t v = READ(offset);
        if (h->access_failed || !nx_gd32_otg_gates(h->io.core))
            return false;
        if ((v & mask) == desired)
            return true;
    }
    return false;
}
static nx_result_t delay(nx_gd32_usb_host_t* h, nx_time_us_t end,
                         uint32_t duration) {
    nx_time_us_t now = nx_time_now_us(), goal;
    if (nx_deadline_finite_after(now, duration + 1U, &goal) != NX_SUCCESS ||
        goal >= end)
        return NX_ERROR_TIMEOUT;
    for (unsigned i = 0; i < 8000000U; i++) {
        nx_time_us_t next = nx_time_now_us();
        if (!nx_gd32_otg_gates(h->io.core))
            return NX_ERROR_STATE;
        if (next < now || next >= end)
            return NX_ERROR_TIMEOUT;
        if (next >= goal)
            return nx_gd32_otg_clock_ok(h->io.core) ? NX_SUCCESS
                                                    : NX_ERROR_STATE;
        now = next;
    }
    return NX_ERROR_TIMEOUT;
}
static uint32_t channel_bits(const nx_gd32_usb_host_t* h, uint32_t bits) {
    return h->io.core == NX_USB_CORE_FS
               ? bits & ~(uint32_t)(HCHINTF_DMAER | HCHINTF_NYET)
               : bits;
}
static bool bus_idle(nx_gd32_usb_host_t* h) {
    if (h->io.core != NX_USB_CORE_FS)
        return raw_bits(h, G(GRSTCTL), GRSTCTL_DMAIDL, GRSTCTL_DMAIDL);
    /* USBFS GRSTCTL[31:11] is reserved. PIO has no AHB master to drain. */
    nx_arch_dsb();
    return clocked(h) && !h->access_failed;
}
static bool flush(nx_gd32_usb_host_t* h, uint32_t command) {
    if (!clocked(h) || !bus_idle(h))
        return false;
    WRITE(G(GRSTCTL), command);
    return raw_bits(h, G(GRSTCTL), command & (GRSTCTL_TXFF | GRSTCTL_RXFF), 0);
}
static void port_bits(nx_gd32_usb_host_t* h, uint32_t original, uint32_t set,
                      uint32_t clear, uint32_t ack) {
    WRITE(PORT,
          (((original & PORT_WRITABLE) | set) & ~clear) | (ack & PORT_CHANGES));
}
static nx_result_t core_start(nx_gd32_usb_host_t* h, nx_time_us_t end) {
    bool fs = h->io.core == NX_USB_CORE_FS;
    bool ulpi = h->io.core == NX_USB_CORE_HS_ULPI;
    if (!clocked(h) ||
        (READ(G(GAHBCS)) & (GAHBCS_GINTEN | (fs ? 0U : GAHBCS_DMAEN))) ||
        READ(G(GINTEN)))
        return NX_ERROR_BUSY;
    h->io.phy = true;
    uint32_t ctl = READ(G(GUSBCS)) & ~(uint32_t)(GUSBCS_FDM | GUSBCS_FHM);
    WRITE(G(GCCFG), 0);
    if (!fs) {
        ctl &= ~(uint32_t)(GUSBCS_EMBPHY | GUSBCS_ULPIEOI | GUSBCS_ULPIEVD);
        ctl |= ulpi ? GUSBCS_ULPIEVD : GUSBCS_EMBPHY;
    }
    WRITE(G(GUSBCS), ctl);
    if (!bus_idle(h))
        return NX_ERROR_BUSY;
    WRITE(G(GRSTCTL), GRSTCTL_CSRST);
    if (!raw_bits(h, G(GRSTCTL), GRSTCTL_CSRST, 0))
        return NX_ERROR_IO;
    nx_result_t r = delay(h, end, 3);
    if (r != NX_SUCCESS)
        return r;
    if (!ulpi) {
        WRITE(G(GCCFG), GCCFG_PWRON | GCCFG_VBUSIG);
        if (!raw_bits(h, G(GCCFG), GCCFG_PWRON | GCCFG_VBUSIG,
                      GCCFG_PWRON | GCCFG_VBUSIG))
            return NX_ERROR_IO;
        r = delay(h, end, 20016U);
        if (r != NX_SUCCESS)
            return r;
    }
    h->forced = true;
    WRITE(G(GUSBCS), (READ(G(GUSBCS)) & ~(uint32_t)GUSBCS_FDM) | GUSBCS_FHM);
    r = delay(h, end, 25020U);
    if (r != NX_SUCCESS)
        return r;
    if (!host_mode(h) ||
        !raw_bits(h, G(GUSBCS), GUSBCS_FDM | GUSBCS_FHM, GUSBCS_FHM))
        return NX_ERROR_STATE;
    if (!flush(h, GRSTCTL_TXFF | (16U << 6)) || !flush(h, GRSTCTL_RXFF))
        return NX_ERROR_IO;
    const nx_gd32_usb_host_config_t* f = h->config;
    uint32_t clock_select = ulpi ? HCTL_30_60MHZ : HCTL_48MHZ;
    WRITE(H(HCTL), clock_select);
    if (!raw_bits(h, H(HCTL), 3U, clock_select))
        return NX_ERROR_IO;
    /* UM 28.7/29.6: after port reset hardware selects the speed-specific SOF
     * interval. */
    WRITE(G(GRFLEN), f->rx_fifo_words);
    WRITE(G(DIEP0TFLEN_HNPTFLEN),
          ((uint32_t)f->nonperiodic_fifo_words << 16) | f->rx_fifo_words);
    WRITE(G(HPTFLEN),
          ((uint32_t)f->periodic_fifo_words << 16) |
              ((uint32_t)f->rx_fifo_words + f->nonperiodic_fifo_words));
    if (!raw_bits(h, G(GRFLEN), 65535U, f->rx_fifo_words) ||
        !raw_bits(h, G(DIEP0TFLEN_HNPTFLEN), UINT32_MAX,
                  ((uint32_t)f->nonperiodic_fifo_words << 16) |
                      f->rx_fifo_words) ||
        !raw_bits(h, G(HPTFLEN), UINT32_MAX,
                  ((uint32_t)f->periodic_fifo_words << 16) |
                      ((uint32_t)f->rx_fifo_words + f->nonperiodic_fifo_words)))
        return NX_ERROR_IO;
    uint32_t mask = 0;
    for (uint8_t i = 0; i < f->channel_count; i++) {
        uint8_t n = channel(h, i);
        if (READ(CH(n, HCHCTL)) & HCHCTL_CEN)
            return NX_ERROR_BUSY;
        WRITE(CH(n, HCHINTF), channel_bits(h, 0x7ffU));
        WRITE(CH(n, HCHINTEN), 0);
        mask |= 1U << n;
    }
    WRITE(H(HACHINTEN), mask);
    r = source(h, true);
    if (r != NX_SUCCESS)
        return r;
    for (unsigned i = 0; i < 8000000U; i++) {
        uint32_t sample = power_sample(h);
        if (!host_mode(h) || !(sample & GPIO_PIN_1))
            return NX_ERROR_STATE;
        if (power_good(h, sample))
            break;
        if (nx_time_now_us() >= end || i == 7999999U)
            return NX_ERROR_TIMEOUT;
    }
    /* HPCS.PP reports external power. Both GD cores require actual VBUS first.
     */
    port_bits(h, READ(PORT), HPCS_PP, 0, PORT_CHANGES);
    if (!raw_bits(h, PORT, HPCS_PP, HPCS_PP))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}
#define IRQ_MASK (GINTEN_HCIE | GINTEN_HPIE | GINTEN_RXFNEIE | GINTEN_DISCIE)
static bool disjoint(const void* p, size_t n, const void* q, size_t m) {
    if (!n || !m)
        return true;
    uintptr_t a = (uintptr_t)p, b = (uintptr_t)q;
    if (!p || !q || n > UINTPTR_MAX - a || m > UINTPTR_MAX - b)
        return false;
    return a + n <= b || b + m <= a;
}
static bool available(const nx_gd32_usb_host_t* h, const void* p, size_t n) {
    return disjoint(p, n, h, sizeof(*h)) &&
           disjoint(p, n, h->config, sizeof(*h->config)) &&
           (!h->config->pipe_channels ||
            disjoint(p, n, h->config->pipe_channels, h->config->channel_count));
}
/* The caller masks the selected packet IRQ before examining the asynchronous
 * borrow. */
static bool outside_request(const nx_gd32_usb_host_t* h, const void* p,
                            size_t n) {
    const nx_usb_host_request_t* q = h->request;
    return !q || (disjoint(p, n, q, sizeof(*q)) &&
                  disjoint(p, n, q->bytes, q->capacity));
}
static bool fault_or_off(const nx_gd32_usb_host_t* h) {
    return !power_good(h, power_sample(h)) ||
           (GPIO_CTL(GPIOD) & power_fields(h)) != 1U ||
           (GPIO_PUD(GPIOD) & power_fields(h)) || (GPIO_OMODE(GPIOD) & 1U) ||
           !(GPIO_OCTL(GPIOD) & GPIO_PIN_0) || !power_gpio();
}
static void terminal(nx_gd32_usb_host_t* h, nx_result_t result) {
    if (!h->request)
        return;
    if (!h->terminal_set) {
        h->terminal = result;
        h->terminal_set = true;
        if (nx_request_state(&h->request->base) == NX_REQUEST_ACTIVE)
            (void)nx_request_transition(&h->request->base, NX_REQUEST_DRAINING);
        if (nx_deadline_finite_after(nx_time_now_us(),
                                     h->config->drain_timeout_us,
                                     &h->drain_until) != NX_SUCCESS)
            h->drain_until = 0U;
    } else if (h->terminal == NX_SUCCESS && result != NX_SUCCESS)
        h->terminal = result;
}
static void port_update(nx_gd32_usb_host_t* h) {
    uint32_t port = READ(PORT);
    h->state.connected = (port & HPCS_PCST) != 0;
    h->state.port_enabled = (port & HPCS_PE) != 0;
    h->state.suspended = (port & HPCS_PSP) != 0;
    uint32_t speed = (port & (uint32_t)HPCS_PS) >> 17U;
    bool high = h->io.core == NX_USB_CORE_HS_ULPI && speed == 0U;
    h->state.speed = high          ? NX_USB_HOST_HIGH_SPEED
                     : speed == 2U ? NX_USB_HOST_LOW_SPEED
                                   : NX_USB_HOST_FULL_SPEED;
    if (h->state.port_enabled && (speed == 3U || (speed == 0U && !high))) {
        h->state.port_enabled = false;
        h->state.closing = true;
        terminal(h, NX_ERROR_IO);
        if (h->power_on)
            (void)source(h, false);
    }
    h->state.frame = READ(H(HFINFR)) & 65535U;
    if (port & PORT_CHANGES)
        port_bits(h, port, 0, 0, port);
    if ((!h->state.connected || !h->state.port_enabled) && h->request)
        terminal(h, NX_ERROR_IO);
}
static bool is_in(const nx_gd32_usb_host_t* h) {
    return (h->pipes[h->active_pipe].endpoint_address & 128U) != 0U;
}
static void receive(nx_gd32_usb_host_t* h) {
    for (unsigned batch = 0; batch < 32 && (READ(G(GINTF)) & GINTF_RXFNEIF);
         batch++) {
        uint32_t item = READ(G(GRSTATP));
        unsigned ch = item & 15U, bytes = (item >> 4) & 2047U,
                 status = (item >> 17) & 15U;
        if (status != GRXSTS_PKTSTS_IN)
            continue;
        bool valid =
            h->request && is_in(h) && channel(h, h->active_pipe) == ch &&
            !h->rx_seen &&
            (nx_request_state(&h->request->base) == NX_REQUEST_ACTIVE ||
             (h->terminal_set && h->terminal == NX_SUCCESS)) &&
            bytes <= h->request->length && bytes <= h->request->capacity;
        /* The hardware entry describes the FIFO words, including oversized
         * packets. Consume the whole entry without writing an invalid loan. */
        for (unsigned i = 0; i < bytes; i += 4U) {
            uint32_t word = READ(USB_DATA_FIFO_OFFSET);
            if (valid)
                for (unsigned j = 0; j < 4U && i + j < bytes; j++)
                    h->request->bytes[i + j] = (uint8_t)(word >> (8U * j));
        }
        if (h->request && channel(h, h->active_pipe) == ch) {
            if (valid) {
                h->received = bytes;
                h->rx_seen = true;
            } else
                terminal(h, NX_ERROR_OVERFLOW);
        }
    }
}
static void channel_progress(nx_gd32_usb_host_t* h) {
    if (!h->request)
        return;
    uint8_t ch = channel(h, h->active_pipe);
    uint32_t flags = READ(CH(ch, HCHINTF)) & channel_bits(h, CHANNEL_FLAGS);
    if (flags) {
        WRITE(CH(ch, HCHINTF), flags);
        if (flags & (HCHINTF_DTER | HCHINTF_REQOVR | HCHINTF_BBER |
                     HCHINTF_USBER | HCHINTF_DMAER))
            terminal(h, NX_ERROR_IO);
        else if (flags & HCHINTF_STALL)
            terminal(h, NX_ERROR_PERMISSION);
        else if (flags & (HCHINTF_NAK | HCHINTF_NYET))
            terminal(h, NX_ERROR_NACK);
        else if (flags & HCHINTF_TF)
            terminal(h, NX_SUCCESS);
        if (flags & HCHINTF_CH) {
            h->halt_seen = true;
            if (!h->terminal_set)
                terminal(h, NX_ERROR_IO);
        }
    }
    nx_time_us_t now = nx_time_now_us();
    if (!h->terminal_set && now >= h->request->base.deadline)
        terminal(h, NX_ERROR_TIMEOUT);
    if (!h->terminal_set)
        return;
    uint32_t ctrl = READ(CH(ch, HCHCTL));
    if (ctrl & HCHCTL_CEN) {
        if (!(ctrl & HCHCTL_CDIS) && ((READ(G(HNPTFQSTAT)) >> 16) & 255U))
            WRITE(CH(ch, HCHCTL), ctrl | HCHCTL_CDIS | HCHCTL_CEN);
    } else if ((h->terminal != NX_SUCCESS || !is_in(h) || h->rx_seen) &&
               h->halt_seen && !(READ(G(GINTF)) & GINTF_RXFNEIF) &&
               bus_idle(h)) {
        if (!h->queue_owned || flush(h, GRSTCTL_TXFF)) {
            WRITE(CH(ch, HCHINTEN), 0);
            nx_arch_dsb();
            uint32_t source_mask = READ(CH(ch, HCHINTEN));
            uint32_t channel_ctl = READ(CH(ch, HCHCTL));
            if (source_mask || (channel_ctl & HCHCTL_CEN) || !host_mode(h) ||
                h->access_failed)
                return;
            if (h->terminal == NX_SUCCESS &&
                (fault_or_off(h) || (READ(G(GINTF)) & GINTF_DISCIF)))
                terminal(h, NX_ERROR_IO);
            if (!host_mode(h) || h->access_failed)
                return;
            size_t count = h->terminal == NX_SUCCESS
                               ? (is_in(h) ? h->received : h->request->length)
                               : 0U;
            nx_usb_host_request_t* q = h->request;
            h->request = NULL;
            h->queue_owned = false;
            nx_request_settle(&q->base, h->terminal, count);
            return;
        }
    }
}
/* Check the retained packet even when the host register bank is inaccessible
 * or a channel mask readback prevented retirement. */
static void check_drain(nx_gd32_usb_host_t* h) {
    if (h->request && h->terminal_set &&
        nx_request_state(&h->request->base) == NX_REQUEST_DRAINING &&
        nx_deadline_expired(h->drain_until, nx_time_now_us()))
        (void)nx_request_transition(&h->request->base, NX_REQUEST_QUARANTINED);
}
static nx_result_t progress(nx_gd32_usb_host_t* h) {
    if (!h || !h->state.started)
        return NX_ERROR_STATE;
    h->access_failed = false;
    if (!host_mode(h)) {
        terminal(h, NX_ERROR_IO);
        if (h->irq)
            NX_USB_IRQ_DISABLE(core_base(h), core_irq(h));
        if (h->power_on)
            (void)source(h, false);
        h->state.closing = true;
        check_drain(h);
        return NX_ERROR_BUSY;
    }
    if (fault_or_off(h) || !nx_gd32_otg_pins_live(&h->io)) {
        h->state.closing = true;
        terminal(h, NX_ERROR_IO);
        if (h->power_on)
            (void)source(h, false);
    }
    uint32_t flags = READ(G(GINTF));
    port_update(h);
    if (flags & GINTF_DISCIF) {
        h->state.closing = true;
        terminal(h, NX_ERROR_IO);
        if (h->power_on)
            (void)source(h, false);
    }
    if (h->reset_until && nx_time_now_us() >= h->reset_until) {
        uint32_t p = READ(PORT);
        port_bits(h, p, 0, HPCS_PRST, 0);
        if (raw_bits(h, PORT, HPCS_PRST, 0) && host_mode(h) &&
            !h->access_failed)
            h->reset_until = 0;
    }
    receive(h);
    channel_progress(h);
    if (flags & GINTF_DISCIF)
        WRITE(G(GINTF), GINTF_DISCIF);
    if (h->access_failed) {
        h->state.closing = true;
        terminal(h, NX_ERROR_IO);
    }
    check_drain(h);
    return h->state.closing ? NX_ERROR_BUSY : NX_SUCCESS;
}
void nx_gd32_usb_host_irq(nx_gd32_usb_host_t* h) {
    if (!h || !h->irq)
        return;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    (void)progress(h);
    nx_arch_irq_restore(guard);
}
static nx_result_t service(void* ctx) {
    if (!task())
        return NX_ERROR_CONTEXT;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = progress(ctx);
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t state(void* ctx, nx_usb_host_state_t* out) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !out || !disjoint(out, sizeof(*out), h, sizeof(*h)) ||
        (h->config && !available(h, out, sizeof(*out))))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!outside_request(h, out, sizeof(*out))) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_INVALID;
    }
    if (h->state.started)
        (void)progress(h);
    *out = h->state;
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
static nx_result_t open_pipe(void* ctx, nx_usb_host_pipe_id_t id,
                             const nx_usb_host_pipe_t* p) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !p || !h->config || id >= h->config->channel_count ||
        !available(h, p, sizeof(*p)))
        return NX_ERROR_INVALID;
    if (p->transfer != NX_USB_HOST_CONTROL || (p->endpoint_address & 127U))
        return NX_ERROR_UNSUPPORTED;
    if (p->device_address > 127U ||
        (p->max_packet != 8U && p->max_packet != 16U && p->max_packet != 32U &&
         p->max_packet != 64U) ||
        (p->speed == NX_USB_HOST_HIGH_SPEED && p->max_packet != 64U) ||
        (p->speed == NX_USB_HOST_LOW_SPEED && p->max_packet != 8U))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = progress(h);
    if (r == NX_SUCCESS) {
        if (h->open[id] || h->request)
            r = NX_ERROR_BUSY;
        else if (h->reset_until || !h->state.connected ||
                 !h->state.port_enabled || h->state.suspended ||
                 p->speed != h->state.speed)
            r = NX_ERROR_STATE;
        else if (p->speed == NX_USB_HOST_LOW_SPEED)
            r = NX_ERROR_UNSUPPORTED;
        else {
            h->pipes[id] = *p;
            h->open[id] = true;
        }
    }
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t close_pipe(void* ctx, nx_usb_host_pipe_id_t id) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !h->config || id >= h->config->channel_count)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = NX_SUCCESS;
    if (h->request && h->active_pipe == id)
        r = NX_ERROR_BUSY;
    else if (!h->open[id])
        r = NX_ERROR_STATE;
    else
        h->open[id] = false;
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t requirements(const void* ctx, nx_usb_host_pipe_id_t id,
                                size_t n,
                                nx_usb_host_storage_requirements_t* out) {
    const nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !h->config || !out || id >= h->config->channel_count ||
        !available(h, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = NX_SUCCESS;
    const nx_usb_host_pipe_t* p = &h->pipes[id];
    if (!outside_request(h, out, sizeof(*out))) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_INVALID;
    }
    if (!h->state.started || h->state.closing || !h->open[id])
        r = NX_ERROR_STATE;
    else if (n > p->max_packet)
        r = NX_ERROR_INVALID;
    else
        *out = (nx_usb_host_storage_requirements_t){
            .capacity = p->endpoint_address & 128U ? p->max_packet : n,
            .alignment = 1U};
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t submit(void* ctx, nx_usb_host_pipe_id_t id,
                          nx_usb_host_request_t* q) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !h->config || !q ||
        ((uintptr_t)q % _Alignof(nx_usb_host_request_t)) ||
        id >= h->config->channel_count || !available(h, q, sizeof(*q)) ||
        !available(h, q->bytes, q->capacity) ||
        !disjoint(q, sizeof(*q), q->bytes, q->capacity) ||
        (!q->bytes && q->capacity))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = progress(h);
    if (r != NX_SUCCESS)
        goto done;
    if (!h->open[id] || h->reset_until || !h->state.connected ||
        !h->state.port_enabled || h->state.suspended) {
        r = NX_ERROR_STATE;
        goto done;
    }
    if (h->request || nx_request_state(&q->base) != NX_REQUEST_READY) {
        r = NX_ERROR_BUSY;
        goto done;
    }
    const nx_usb_host_pipe_t* p = &h->pipes[id];
    bool in = (p->endpoint_address & 128U) != 0;
    if (q->length > p->max_packet ||
        q->capacity < (in ? p->max_packet : q->length) ||
        (q->setup && (in || q->length != 8U || q->data1))) {
        r = NX_ERROR_INVALID;
        goto done;
    }
    if (nx_time_now_us() >= q->base.deadline) {
        r = NX_ERROR_TIMEOUT;
        goto done;
    }
    uint8_t ch = channel(h, id);
    uint32_t queue = READ(G(HNPTFQSTAT));
    size_t words = (q->length + 3U) / 4U;
    if ((READ(CH(ch, HCHCTL)) & HCHCTL_CEN) || !((queue >> 16) & 255U) ||
        (!in && (queue & 65535U) < words)) {
        r = NX_ERROR_BUSY;
        goto done;
    }
    uint32_t ctl = PIPE_CTL_DAR(p->device_address) |
                   PIPE_CTL_EPMPL(p->max_packet) | (in ? HCHCTL_EPDIR : 0U);
    uint32_t extent = (in ? p->max_packet : (uint32_t)q->length) |
                      PIPE_XFER_PCNT(1U) |
                      (q->setup   ? PIPE_DPID_SETUP
                       : q->data1 ? PIPE_DPID_DATA1
                                  : PIPE_DPID_DATA0);
    /* UM 29: program an idle channel, then interrupts and packet length.
     * No request or buffer is borrowed until the inert plan reads back. */
    WRITE(CH(ch, HCHCTL), ctl);
    WRITE(CH(ch, HCHINTF), channel_bits(h, 0x7ffU));
    WRITE(CH(ch, HCHINTEN), channel_bits(h, CHANNEL_FLAGS));
    WRITE(CH(ch, HCHLEN), extent);
    if (READ(CH(ch, HCHCTL)) != ctl || READ(CH(ch, HCHLEN)) != extent ||
        READ(CH(ch, HCHINTEN)) != channel_bits(h, CHANNEL_FLAGS) ||
        !host_mode(h) || h->access_failed) {
        h->state.closing = true;
        r = NX_ERROR_IO;
        goto done;
    }
    r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS)
        goto done;
    h->request = q;
    h->active_pipe = id;
    h->received = 0;
    h->rx_seen = false;
    h->terminal_set = h->halt_seen = false;
    h->queue_owned = !in && q->length != 0U;
    WRITE(CH(ch, HCHCTL), ctl | HCHCTL_CEN);
    nx_arch_dsb();
    if (!in)
        for (size_t i = 0; i < q->length; i += 4U) {
            uint32_t word = 0;
            for (size_t j = 0; j < 4U && i + j < q->length; j++)
                word |= (uint32_t)q->bytes[i + j] << (8U * j);
            WRITE((uint32_t)(USB_DATA_FIFO_OFFSET +
                             (uint32_t)ch * USB_DATA_FIFO_OFFSET),
                  word);
        }
done:
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t cancel(void* ctx, nx_usb_host_pipe_id_t id,
                          nx_usb_host_request_t* q) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !q || !h->config || id >= h->config->channel_count)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (h->request == q && h->active_pipe == id) {
        terminal(h, NX_ERROR_CANCELLED);
        if (host_mode(h))
            channel_progress(h);
        check_drain(h);
        r = NX_SUCCESS;
    }
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t port_reset(void* ctx, nx_time_us_t deadline) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = progress(h);
    nx_time_us_t now = nx_time_now_us(), goal;
    if (r != NX_SUCCESS)
        goto out;
    if (h->request || h->reset_until) {
        r = NX_ERROR_BUSY;
        goto out;
    }
    if (!h->state.connected || h->state.suspended) {
        r = NX_ERROR_STATE;
        goto out;
    }
    if (nx_deadline_finite_after(now, 10001U, &goal) != NX_SUCCESS ||
        goal >= deadline) {
        r = NX_ERROR_TIMEOUT;
        goto out;
    }
    h->reset_until = goal;
    port_bits(h, READ(PORT), HPCS_PRST, 0, 0);
    if (!raw_bits(h, PORT, HPCS_PRST, HPCS_PRST)) {
        r = NX_ERROR_IO;
        goto out;
    }
    nx_arch_irq_restore(guard);
    for (unsigned i = 0; i < 8000000U; i++) {
        now = nx_time_now_us();
        if (!host_mode(h))
            return NX_ERROR_STATE;
        if (now >= goal) {
            guard = nx_arch_irq_save();
            r = progress(h);
            if (r == NX_SUCCESS && h->reset_until)
                r = NX_ERROR_BUSY;
            nx_arch_irq_restore(guard);
            return now >= deadline ? NX_ERROR_TIMEOUT : r;
        }
    }
    return NX_ERROR_TIMEOUT;
out:
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t suspend_port(void* ctx, bool suspended,
                                nx_time_us_t deadline) {
    (void)ctx;
    (void)suspended;
    (void)deadline;
    return task() ? NX_ERROR_UNSUPPORTED : NX_ERROR_CONTEXT;
}
static nx_result_t stop_port(void* ctx) {
    nx_gd32_usb_host_t* h = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h)
        return NX_ERROR_INVALID;
    if (!h->config)
        return NX_SUCCESS;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    h->state.closing = true;
    nx_result_t r = NX_ERROR_BUSY;
    h->access_failed = false;
    /* Withdraw board power independently of host-clock or wake ownership. */
    if (h->power_on)
        (void)source(h, false);
    terminal(h, NX_ERROR_CANCELLED);
    if (h->io.gate && nx_gd32_otg_wake_used(h->io.core))
        goto out;
    if (h->request) {
        if (host_mode(h)) {
            receive(h);
            channel_progress(h);
        }
        if (h->request)
            goto out;
    }
    if (h->reset_until) {
        if (!host_mode(h) || nx_time_now_us() < h->reset_until)
            goto out;
        port_bits(h, READ(PORT), 0, HPCS_PRST, 0);
        if (!raw_bits(h, PORT, HPCS_PRST, 0) || !host_mode(h) ||
            h->access_failed)
            goto out;
        h->reset_until = 0;
    }
    if (h->irq) {
        if (!host_mode(h))
            goto out;
        WRITE(G(GINTEN), 0);
        WRITE(G(GAHBCS), 0);
        NX_USB_IRQ_DISABLE(core_base(h), core_irq(h));
        NVIC_ClearPendingIRQ(core_irq(h));
        nx_arch_dsb();
        uint32_t interrupt_mask = READ(G(GINTEN));
        uint32_t global_ctl = READ(G(GAHBCS));
        if (interrupt_mask || (global_ctl & GAHBCS_GINTEN) ||
            nx_gd32_otg_irq_used(h->io.core) || !host_mode(h) ||
            h->access_failed)
            goto out;
        h->irq = false;
    }
    if (h->io.phy && !h->role_until) {
        if (!clocked(h) || nx_gd32_otg_irq_used(h->io.core))
            goto out;
        if (host_mode(h)) {
            WRITE(H(HACHINTEN), 0);
            if (READ(H(HACHINTEN)))
                goto out;
            for (uint8_t i = 0; i < h->config->channel_count; i++) {
                uint8_t ch = channel(h, i);
                if (READ(CH(ch, HCHCTL)) & HCHCTL_CEN)
                    goto out;
                WRITE(CH(ch, HCHINTEN), 0);
                if (READ(CH(ch, HCHINTEN)))
                    goto out;
            }
            port_bits(h, READ(PORT), 0, HPCS_PP, PORT_CHANGES);
            if (!raw_bits(h, PORT, HPCS_PP, 0) || !host_mode(h) ||
                h->access_failed)
                goto out;
        } else if (h->state.started)
            goto out;
        if (h->power_on && (source(h, false) != NX_SUCCESS))
            goto out;
        if (h->ever_powered && !discharged(h))
            goto out;
        WRITE(G(GCCFG), 0);
        WRITE(G(GUSBCS),
              READ(G(GUSBCS)) & ~(uint32_t)(GUSBCS_FHM | GUSBCS_FDM |
                                            (h->io.core == NX_USB_CORE_HS_ULPI
                                                 ? GUSBCS_ULPIEVD
                                                 : 0U)));
        if (!raw_bits(h, G(GCCFG), GCCFG_PWRON | GCCFG_VBUSIG, 0) ||
            !raw_bits(h, G(GUSBCS), GUSBCS_FHM | GUSBCS_FDM, 0))
            goto out;
        if (h->forced) {
            if (nx_deadline_finite_after(nx_time_now_us(), 25021U,
                                         &h->role_until) != NX_SUCCESS)
                goto out;
            goto out;
        }
        h->io.phy = false;
    }
    if (h->role_until) {
        if ((h->ever_powered && !discharged(h)) || !clocked(h) ||
            nx_time_now_us() < h->role_until ||
            !raw_bits(h, G(GUSBCS), GUSBCS_FHM | GUSBCS_FDM, 0))
            goto out;
        h->io.phy = false;
        h->role_until = 0;
        h->forced = false;
    }
    if (h->io.priority) {
        if (nx_gd32_otg_irq_used(h->io.core))
            goto out;
        NVIC_SetPriority(core_irq(h), h->io.old_priority);
        nx_arch_dsb();
        if (NVIC_GetPriority(core_irq(h)) != h->io.old_priority)
            goto out;
        h->io.priority = false;
    }
    if (h->io.ulpi_gate || h->io.gate) {
        if (nx_gd32_otg_irq_used(h->io.core) ||
            (h->io.core == NX_USB_CORE_FS ? RCU_AHB2RST & RCU_AHB2RST_USBFSRST
                                          : RCU_AHB1RST & RCU_AHB1RST_USBHSRST))
            goto out;
        if (h->io.ulpi_gate) {
            rcu_periph_clock_disable(RCU_USBHSULPI);
            nx_arch_dsb();
            if (RCU_AHB1EN & RCU_AHB1EN_USBHSULPIEN)
                goto out;
            h->io.ulpi_gate = false;
        }
        if (h->io.gate) {
            rcu_periph_clock_disable(core_gate(h->io.core));
            nx_arch_dsb();
            if (core_enabled(h->io.core))
                goto out;
            h->io.gate = false;
        }
    }
    r = nx_gd32_otg_pins_release(&h->io);
    if (r != NX_SUCCESS)
        goto out;
    r = power_release(h);
    if (r != NX_SUCCESS)
        goto out;
    *h = (nx_gd32_usb_host_t){0};
out:
    check_drain(h);
    nx_arch_irq_restore(guard);
    return r;
}
const nx_usb_host_ops_t nx_gd32_usb_host_ops = {.open = open_pipe,
                                                .close = close_pipe,
                                                .submit = submit,
                                                .cancel = cancel,
                                                .service = service,
                                                .state = state,
                                                .reset = port_reset,
                                                .suspend = suspend_port,
                                                .stop = stop_port,
                                                .requirements = requirements};
nx_result_t nx_gd32_usb_host_close(nx_gd32_usb_host_t* h) {
    return stop_port(h);
}
nx_result_t nx_gd32_usb_host_configure(nx_gd32_usb_host_t* h,
                                       const nx_gd32_usb_host_config_t* f) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!h || !f || !disjoint(h, sizeof(*h), f, sizeof(*f)) ||
        !f->channel_count || f->channel_count > 2 ||
        (f->core != NX_USB_CORE_FS && f->core != NX_USB_CORE_HS_INTERNAL_FS &&
         f->core != NX_USB_CORE_HS_ULPI) ||
        f->ulpi_clock_hz != (f->core == NX_USB_CORE_HS_ULPI ? 60000000U : 0U) ||
        f->init_timeout_us < 46000U || !f->drain_timeout_us ||
        f->priority > 15U || f->rx_fifo_words < 48 ||
        f->nonperiodic_fifo_words < 16 || f->periodic_fifo_words < 16 ||
        (uint32_t)f->rx_fifo_words + f->nonperiodic_fifo_words +
                f->periodic_fifo_words >
            (f->core == NX_USB_CORE_FS ? USBFS_MAX_FIFO_WORDLEN
                                       : USBHS_MAX_FIFO_WORDLEN))
        return NX_ERROR_INVALID;
    if (h->config || h->state.started || nx_gd32_otg_irq_used(f->core) ||
        core_enabled(f->core) ||
        (f->core != NX_USB_CORE_FS && (RCU_AHB1EN & RCU_AHB1EN_USBHSULPIEN)))
        return NX_ERROR_BUSY;
    if (!nx_gd32_otg_clock_ok(f->core))
        return NX_ERROR_STATE;
    if (f->pipe_channels) {
        if (!disjoint(h, sizeof(*h), f->pipe_channels, f->channel_count))
            return NX_ERROR_INVALID;
        uint8_t seen = 0;
        for (uint8_t i = 0; i < f->channel_count; i++) {
            uint8_t n = f->pipe_channels[i];
            if (n >= f->channel_count || (seen & (1U << n)))
                return NX_ERROR_INVALID;
            seen |= (uint8_t)(1U << n);
        }
    }
    nx_time_us_t deadline;
    if (nx_deadline_finite_after(nx_time_now_us(), f->init_timeout_us,
                                 &deadline) != NX_SUCCESS)
        return NX_ERROR_TIMEOUT;
    h->config = f;
    h->io.core = f->core;
    nx_result_t r = power_claim(h);
    if (r != NX_SUCCESS)
        return r;
    if (!may_source(h))
        return NX_ERROR_BUSY;
    r = nx_gd32_otg_pins_claim(&h->io);
    if (r != NX_SUCCESS)
        return r;
    h->io.gate = true;
    rcu_periph_clock_enable(core_gate(h->io.core));
    if (f->core == NX_USB_CORE_HS_ULPI) {
        h->io.ulpi_gate = true;
        rcu_periph_clock_enable(RCU_USBHSULPI);
    }
    nx_arch_dsb();
    r = core_start(h, deadline);
    if (r != NX_SUCCESS) {
        if (h->power_on)
            (void)source(h, false);
        return r;
    }
    h->io.old_priority = (uint8_t)NVIC_GetPriority(core_irq(h));
    h->io.priority = true;
    NVIC_SetPriority(core_irq(h), f->priority);
    nx_arch_dsb();
    if (NVIC_GetPriority(core_irq(h)) != f->priority) {
        (void)source(h, false);
        return NX_ERROR_IO;
    }
    h->state.started = true;
    h->irq = true;
    WRITE(G(GINTEN), IRQ_MASK);
    NX_USB_IRQ_ENABLE(core_base(h), core_irq(h), f->priority, __NVIC_PRIO_BITS);
    WRITE(G(GAHBCS), GAHBCS_GINTEN);
    nx_arch_dsb();
    if (!host_mode(h) || !raw_bits(h, G(GINTEN), IRQ_MASK, IRQ_MASK) ||
        !raw_bits(h, G(GAHBCS), GAHBCS_GINTEN, GAHBCS_GINTEN) ||
        !NX_USB_IRQ_ENABLED(core_base(h), core_irq(h)) || fault_or_off(h)) {
        (void)source(h, false);
        return NX_ERROR_STATE;
    }
    return NX_SUCCESS;
}
