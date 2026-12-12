/**
 * \file gd_quad_impl.h
 * \brief Shared single and quad SPI data phases with family pad control.
 * \author Nexus Team
 */
static nx_result_t wait_for(uint32_t mask, uint32_t required,
                            nx_time_us_t deadline) {
    for (unsigned polls = 0U; polls < 65536U; ++polls) {
        if (!live() || (SPI_STAT(GD_QUAD_SPI) & ERRORS))
            return NX_ERROR_IO;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        if ((SPI_STAT(GD_QUAD_SPI) & mask) == required)
            return NX_SUCCESS;
    }
    return NX_ERROR_IO;
}
static bool independent(const nx_gd_quad_t* p, const void* value,
                        size_t length) {
#ifdef GD_QUAD_AFIO
    if (nx_io_dispatch_overlap(value, length,
                               (const void*)(uintptr_t)GD_QUAD_AFIO, 0x400U))
        return false;
#endif
    return !nx_io_dispatch_overlap(value, length, p, sizeof(*p)) &&
           !nx_io_dispatch_overlap(value, length, p->config,
                                   sizeof(*p->config)) &&
           !nx_io_dispatch_overlap(
               value, length, (const void*)(uintptr_t)GD_QUAD_SPI, 0x400U) &&
           !nx_io_dispatch_overlap(
               value, length, (const void*)(uintptr_t)GD_QUAD_GPIO, 0x400U) &&
           !nx_io_dispatch_overlap(value, length, (const void*)(uintptr_t)RCU,
                                   0x400U);
}
static nx_result_t check(const nx_gd_quad_t* p, const nx_spi_segment_t* phases,
                         const uint8_t* lanes, size_t count,
                         const size_t* out) {
    if (!independent(p, phases, count * sizeof(*phases)) ||
        !independent(p, lanes, count) || !independent(p, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    size_t remaining = 256U;
    for (size_t i = 0; i < count; ++i) {
        if ((lanes[i] != 1U && lanes[i] != 4U) || phases[i].words > remaining)
            return NX_ERROR_UNSUPPORTED;
        if ((phases[i].tx && !independent(p, phases[i].tx, phases[i].words)) ||
            (phases[i].rx && !independent(p, phases[i].rx, phases[i].words)))
            return NX_ERROR_INVALID;
        remaining -= phases[i].words;
    }
    return NX_SUCCESS;
}
static uint32_t phase_mode(const nx_spi_segment_t* phase, uint8_t lanes) {
    if (lanes == 1U)
        return GD_QUAD_SINGLE_MODE;
    return SPI_QCTL_QMOD | (phase->tx ? 0U : (uint32_t)SPI_QCTL_QRD);
}
static bool select_peer(nx_gd_quad_t* owner, uint32_t mode) {
    const uint32_t setup = CONTROL & ~(uint32_t)SPI_CTL0_SPIEN;
    SPI_CTL0(GD_QUAD_SPI) = setup;
    nx_arch_dsb();
    if (SPI_CTL0(GD_QUAD_SPI) != setup || !direction(owner, mode))
        return false;
    spi_enable(GD_QUAD_SPI);
    nx_arch_dsb();
    return SPI_CTL0(GD_QUAD_SPI) == CONTROL && chip_select(false);
}
static bool frame_selected(uint32_t mode) {
    return pins() && !(GPIO_OCTL(GD_QUAD_GPIO) & CS) &&
           SPI_QCTL(GD_QUAD_SPI) == mode && SPI_CTL0(GD_QUAD_SPI) == CONTROL &&
           SPI_CTL1(GD_QUAD_SPI) == 0U;
}
static nx_result_t phase(nx_gd_quad_t* owner, const nx_spi_segment_t* s,
                         uint8_t lanes, nx_time_us_t deadline,
                         size_t* complete) {
    const bool quad_send = lanes == 4U && s->tx;
    const uint32_t mode = phase_mode(s, lanes);
    nx_result_t r = wait_for(IDLE_MASK, SPI_STAT_TBE, deadline);
    if (r != NX_SUCCESS)
        return r;
    if (!pins() || SPI_CTL0(GD_QUAD_SPI) != CONTROL || !direction(owner, mode))
        return NX_ERROR_IO;
    for (size_t i = 0; i < s->words; ++i) {
        const uint8_t byte =
            s->tx ? ((const uint8_t*)s->tx)[i] : (uint8_t)s->dummy;
        if ((SPI_STAT(GD_QUAD_SPI) & (IDLE_MASK | SPI_STAT_RBNE | ERRORS)) !=
                SPI_STAT_TBE ||
            !frame_selected(mode))
            return NX_ERROR_IO;
        spi_i2s_data_transmit(GD_QUAD_SPI, byte);
        uint8_t received = 0U;
        if (!quad_send) {
            r = wait_for(SPI_STAT_RBNE, SPI_STAT_RBNE, deadline);
            if (r != NX_SUCCESS)
                return r;
            received = (uint8_t)spi_i2s_data_receive(GD_QUAD_SPI);
        }
        r = wait_for(IDLE_MASK, SPI_STAT_TBE, deadline);
        if (r != NX_SUCCESS)
            return r;
        if (!frame_selected(mode))
            return NX_ERROR_IO;
        if (s->rx)
            ((uint8_t*)s->rx)[i] = received;
        ++*complete;
    }
    return NX_SUCCESS;
}
static bool quiesce(nx_gd_quad_t* p) {
    return reset(p) && (!p->pads || withdraw_pads(p));
}
nx_result_t nx_gd_quad_transfer(void* context, const nx_spi_segment_t* phases,
                                const uint8_t* lanes, size_t count,
                                nx_time_us_t deadline, size_t* complete) {
    nx_gd_quad_t* const p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->ready || p->fault)
        return NX_ERROR_STATE;
    if (p->active)
        return NX_ERROR_BUSY;
    nx_result_t r = check(p, phases, lanes, count, complete);
    if (r != NX_SUCCESS)
        return r;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!live() || !pins() || !cold() || !(GPIO_OCTL(GD_QUAD_GPIO) & CS))
        return NX_ERROR_STATE;
    p->active = true;
    *complete = 0U;
    r = select_peer(p, phase_mode(&phases[0], lanes[0])) ? NX_SUCCESS
                                                         : NX_ERROR_IO;
    for (size_t i = 0U; i < count && r == NX_SUCCESS; ++i)
        r = phase(p, &phases[i], lanes[i], deadline, complete);
    if (r == NX_SUCCESS) {
        if (!pins() || !chip_select(true) || !direction(p, 0U))
            r = NX_ERROR_IO;
        else {
            SPI_CTL0(GD_QUAD_SPI) = 0U;
            nx_arch_dsb();
            if (!cold())
                r = NX_ERROR_IO;
            else if (nx_deadline_expired(deadline, nx_time_now_us()))
                r = NX_ERROR_TIMEOUT;
        }
    }
    if (r != NX_SUCCESS) {
        p->fault = true;
        if (!quiesce(p))
            r = NX_ERROR_IO;
    }
    p->active = false;
    return r;
}
nx_result_t nx_gd_quad_recover(void* context) {
    nx_gd_quad_t* const p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->ready)
        return NX_ERROR_STATE;
    if (p->active)
        return NX_ERROR_BUSY;
    p->fault = true;
    if (!quiesce(p))
        return NX_ERROR_IO;
    p->fault = false;
    return NX_SUCCESS;
}
