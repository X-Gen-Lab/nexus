/**
 * \file            can_test.cpp
 * \brief           F103xB mailbox, FIFO and PMA ownership contracts.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "can_model.h"
#include <gtest/gtest.h>

extern "C" {
#include "can_controller.h"
#include "drivers/can/instance.h"
#include "nexus/arch/arch.h"
}

RCC_TypeDef nx_can_model_rcc;
CAN_TypeDef nx_can_model_can1;

namespace {
constexpr uint32_t all_empty = CAN_TSR_TME0 | CAN_TSR_TME1 | CAN_TSR_TME2;
constexpr uint32_t completion =
    CAN_TSR_RQCP0 | CAN_TSR_TXOK0 | CAN_TSR_ALST0 | CAN_TSR_TERR0;
constexpr uint32_t test_timing = CAN_BTR_SILM | CAN_BTR_LBKM |
                                 (12U << CAN_BTR_TS1_Pos) |
                                 (1U << CAN_BTR_TS2_Pos);
constexpr unsigned single_banks =
    sizeof(CAN1->sFilterRegister) / sizeof(CAN1->sFilterRegister[0]);
static_assert(single_banks == 14U);
unsigned writes;
unsigned can_resets;
uint32_t irq;
uint64_t now_us;
bool immediate;
bool abort_held;
bool init_held;
bool gate_held;
bool fifo_held;
bool filter_write_held;
uint32_t arriving_id;
bool ack_held;
bool launch_held;
bool privileged;

void idle() {
    nx_can_model_can1 = {};
    CAN1->MCR = CAN_MCR_SLEEP | CAN_MCR_DBF;
    CAN1->MSR = CAN_MSR_SLAK;
    CAN1->TSR = all_empty;
    CAN1->FMR = CAN_FMR_FINIT;
}

void complete_tx() {
    auto& tx = CAN1->sTxMailBox[0];
    auto& rx = CAN1->sFIFOMailBox[0];
    rx.RIR = tx.TIR & ~static_cast<uint32_t>(CAN_TI0R_TXRQ);
    rx.RDTR = tx.TDTR;
    rx.RDLR = tx.TDLR;
    rx.RDHR = tx.TDHR;
    tx.TIR &= ~static_cast<uint32_t>(CAN_TI0R_TXRQ);
    CAN1->RF0R = 1U;
    CAN1->TSR = all_empty | CAN_TSR_RQCP0 | CAN_TSR_TXOK0;
}

volatile uint32_t* register_at(uintptr_t base, unsigned offset) {
    if (base != reinterpret_cast<uintptr_t>(CAN1) || offset >= sizeof(*CAN1) ||
        offset % sizeof(uint32_t) != 0U) {
        ADD_FAILURE() << "MMIO outside the F103 CAN1 register block: "
                      << offset;
        return nullptr;
    }
    return reinterpret_cast<volatile uint32_t*>(base + offset);
}

class Can : public testing::Test {
  protected:
    nx_stm32f1_can_t state{};
    nx_can_port_t port{&nx_stm32f1_can_ops, &state};
    nx_can_tx_request_t tx{};

    void SetUp() override {
        nx_can_model_rcc = {};
        idle();
        writes = can_resets = irq = arriving_id = 0U;
        now_us = 100U;
        immediate = privileged = true;
        abort_held = init_held = gate_held = fifo_held = filter_write_held =
            launch_held = ack_held = false;
        nx_request_initialize(&tx.base);
    }

    void ready(nx_can_format_t format, uint32_t id, uint64_t deadline = 2000U) {
        nx_can_frame_t frame{
            id, format, NX_CAN_DATA, 8U, {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U}};
        ASSERT_EQ(NX_SUCCESS, nx_can_tx_prepare(&tx, &frame, deadline));
    }

    void result(nx_result_t expected, size_t bytes) {
        nx_result_t actual = NX_ERROR_STATE;
        size_t transferred = SIZE_MAX;
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&tx.base, &actual, &transferred));
        EXPECT_EQ(expected, actual);
        EXPECT_EQ(bytes, transferred);
    }

    nx_can_filter_domain_t single_domain(const nx_can_filter_t* filters,
                                         size_t count) {
        nx_can_filter_domain_t domain{};
        domain.primary = reinterpret_cast<uintptr_t>(CAN1);
        domain.clock_enable = &RCC->APB1ENR;
        domain.primary_clock_mask = RCC_APB1ENR_CAN1EN;
        domain.filters = filters;
        domain.filter_count = count;
        domain.split = single_banks;
        return domain;
    }
};
} /* namespace */

extern "C" uint32_t nx_can_model_irq(void) {
    return irq;
}
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    (void)state;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now_us;
}

extern "C" uint32_t nx_can_model_read_offset(uintptr_t base, unsigned offset) {
    const auto* reg = register_at(base, offset);
    return reg != nullptr ? *reg : 0U;
}

extern "C" void nx_can_model_write_offset(uintptr_t base, unsigned offset,
                                          uint32_t value) {
    if (auto* reg = register_at(base, offset)) {
        nx_can_model_write(reg, value);
    }
}

extern "C" void nx_can_model_write(volatile uint32_t* reg, uint32_t value) {
    ++writes;
    if (reg == &RCC->APB1ENR && gate_held) {
        return;
    }
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_CAN1RST) != 0U) {
        ++can_resets;
        EXPECT_EQ(0U, value & RCC_APB1RSTR_USBRST);
        idle();
    }
    if (reg == &CAN1->MCR && !init_held) {
        CAN1->MSR = (value & CAN_MCR_INRQ) != 0U ? CAN_MSR_INAK : 0U;
    }
    if (reg == &CAN1->TSR) {
        if ((value & CAN_TSR_RQCP0) != 0U && !ack_held) {
            CAN1->TSR &= ~completion;
        }
        if ((value & CAN_TSR_ABRQ0) != 0U && !abort_held) {
            CAN1->sTxMailBox[0].TIR &= ~static_cast<uint32_t>(CAN_TI0R_TXRQ);
            CAN1->TSR = all_empty | CAN_TSR_RQCP0;
        }
        return;
    }
    if (reg == &CAN1->RF0R || reg == &CAN1->RF1R) {
        if ((value & CAN_RF0R_RFOM0) != 0U) {
            constexpr uint32_t fields = CAN_RF0R_FMP0 | CAN_RF0R_RFOM0;
            if (fifo_held) {
                *reg |= CAN_RF0R_RFOM0;
                return;
            }
            const uint32_t count = *reg & CAN_RF0R_FMP0;
            if (count != 0U) {
                if (arriving_id == 0U || reg == &CAN1->RF1R) {
                    *reg = (*reg & ~fields) | (count - 1U);
                } else {
                    CAN1->sFIFOMailBox[0].RIR = arriving_id
                                                << CAN_RI0R_STID_Pos;
                    *reg &= ~static_cast<uint32_t>(CAN_RF0R_RFOM0);
                    arriving_id = 0U;
                }
            }
        }
        *reg &= ~(value & static_cast<uint32_t>(CAN_RF0R_FOVR0));
        return;
    }
    if (reg == &CAN1->sFilterRegister[single_banks - 1U].FR1 &&
        filter_write_held)
        return;
    if (reg == &CAN1->sTxMailBox[0].TIR && launch_held)
        return;
    *reg = value;
    if (reg == &CAN1->sTxMailBox[0].TIR && (value & CAN_TI0R_TXRQ) != 0U) {
        CAN1->TSR &= ~static_cast<uint32_t>(CAN_TSR_TME0);
        if (immediate) {
            complete_tx();
        }
    }
}

TEST_F(Can, SingleDomainProgramsAllFourteenBanksWithIndependentFifos) {
    constexpr unsigned last = single_banks - 1U;
    nx_can_filter_t filters[single_banks]{};
    for (unsigned bank = 0U; bank < last; ++bank) {
        filters[bank] = {0x123U + bank,
                         0x7F0U,
                         NX_CAN_STANDARD,
                         static_cast<uint16_t>(bank + 1U),
                         static_cast<uint8_t>(bank),
                         0U,
                         0U,
                         static_cast<uint8_t>(bank),
                         false,
                         true};
    }
    filters[last] = {
        0x1FFFFFFFU, 0x1FFFFF00U, NX_CAN_EXTENDED, 902U, last, 0U, 1U, 0U,
        true,        true};
    auto domain = single_domain(filters, single_banks);
    RCC->APB1ENR = RCC_APB1ENR_TIM2EN;

    ASSERT_EQ(NX_SUCCESS, nx_can_filter_domain_initialize(&domain));
    EXPECT_EQ(RCC_APB1ENR_CAN1EN | RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
    EXPECT_EQ(0U, CAN1->FMR);
    EXPECT_EQ(0U, CAN1->FM1R);
    EXPECT_EQ(CAN_FS1R_FSC, CAN1->FS1R);
    EXPECT_EQ(CAN_FA1R_FACT, CAN1->FA1R);
    EXPECT_EQ(1U << last, CAN1->FFA1R);
    for (unsigned bank = 0U; bank < last; ++bank) {
        SCOPED_TRACE(bank);
        EXPECT_EQ((0x123U + bank) << CAN_RI0R_STID_Pos,
                  CAN1->sFilterRegister[bank].FR1);
        EXPECT_EQ((0x7F0U << CAN_RI0R_STID_Pos) | CAN_RI0R_IDE | CAN_RI0R_RTR,
                  CAN1->sFilterRegister[bank].FR2);
    }
    EXPECT_EQ((0x1FFFFFFFU << CAN_RI1R_EXID_Pos) | CAN_RI1R_IDE | CAN_RI1R_RTR,
              CAN1->sFilterRegister[last].FR1);
    EXPECT_EQ((0x1FFFFF00U << CAN_RI1R_EXID_Pos) | CAN_RI1R_IDE | CAN_RI1R_RTR,
              CAN1->sFilterRegister[last].FR2);
    EXPECT_EQ(NX_SUCCESS, nx_can_filter_domain_stop(&domain));
    EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
}

TEST_F(Can, SingleDomainRejectsMalformedFilterBeforeClockOrRegisterWrites) {
    const nx_can_filter_t invalid[] = {
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 2U, 14U, 0U, 1U, 0U, false, true},
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 2U, 14U, 1U, 1U, 0U, false, true},
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 2U, 0U, 0U, 1U, 0U, false, true},
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 1U, 13U, 0U, 1U, 0U, false, true},
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 2U, 13U, 0U, 2U, 0U, false, true},
        {0x124U, 0x7FFU, NX_CAN_STANDARD, 2U, 13U, 0U, 1U, 1U, false, true},
        {0x800U, 0x7FFU, NX_CAN_STANDARD, 2U, 13U, 0U, 1U, 0U, false, true},
    };
    nx_can_filter_t filters[2]{
        {0x123U, 0x7FFU, NX_CAN_STANDARD, 1U, 0U, 0U, 0U, 0U, false, true}, {}};
    RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
    for (const auto& malformed : invalid) {
        SCOPED_TRACE(&malformed - invalid);
        filters[1] = malformed;
        auto domain = single_domain(filters, 2U);
        EXPECT_EQ(NX_ERROR_INVALID, nx_can_filter_domain_initialize(&domain));
        EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
        EXPECT_EQ(0U, writes);
        EXPECT_FALSE(domain.configured);
        EXPECT_FALSE(domain.retained);
    }
}

TEST_F(Can, PollingCan1ReportsBothFilterTagsWithoutLeavingFifo1Behind) {
    constexpr unsigned last = single_banks - 1U;
    const nx_can_filter_t filters[] = {
        {0x123U, 0x7FFU, NX_CAN_STANDARD, 901U, 0U, 0U, 0U, 0U, false, true},
        {0x1FFFFFFFU, 0x1FFFFF00U, NX_CAN_EXTENDED, 902U, last, 0U, 1U, 0U,
         true, true}};
    auto domain = single_domain(filters, 2U);
    RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
    /* Single CAN may toggle FINIT while preserving the other FMR bits. */
    constexpr uint32_t reset_fields = 0x2A1C0E00U;
    CAN1->FMR |= reset_fields;

    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, &domain));
    EXPECT_EQ(reset_fields, CAN1->FMR);
    EXPECT_EQ((1U << last) | 1U, CAN1->FA1R);
    EXPECT_EQ(1U << last, CAN1->FFA1R);
    EXPECT_EQ(0U, CAN1->IER);
    EXPECT_EQ(NX_ERROR_BUSY, nx_can_filter_domain_stop(&domain));

    CAN1->sFIFOMailBox[0].RIR = 0x123U << CAN_RI0R_STID_Pos;
    CAN1->sFIFOMailBox[0].RDTR = 2U;
    CAN1->sFIFOMailBox[0].RDLR = 0xBBAAU;
    CAN1->sFIFOMailBox[1].RIR =
        (0x1FFFFFFFU << CAN_RI1R_EXID_Pos) | CAN_RI1R_IDE | CAN_RI1R_RTR;
    CAN1->sFIFOMailBox[1].RDTR = 4U;
    CAN1->RF1R = CAN_RF1R_FOVR1 | 1U;
    ready(NX_CAN_STANDARD, 0x123U);
    EXPECT_EQ(NX_ERROR_BUSY, nx_can_port_submit(&port, &tx));
    CAN1->RF0R = 2U;

    nx_can_event_t event{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(901U, event.filter_tag);
    EXPECT_EQ(0x123U, event.frame.id);
    EXPECT_EQ(0xAAU, event.frame.data[0]);
    EXPECT_EQ(0U, event.flags & NX_CAN_FILTER_UNKNOWN);

    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(902U, event.filter_tag);
    EXPECT_EQ(0x1FFFFFFFU, event.frame.id);
    EXPECT_EQ(NX_CAN_REMOTE, event.frame.kind);
    EXPECT_EQ(0U, event.flags & NX_CAN_FILTER_UNKNOWN);
    EXPECT_EQ(1U, CAN1->RF0R & CAN_RF0R_FMP0);

    CAN1->sFIFOMailBox[0].RDTR = 1U << CAN_RDT0R_FMI_Pos;
    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(0U, event.filter_tag);
    EXPECT_NE(0U, event.flags & NX_CAN_FILTER_UNKNOWN);
    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(NX_CAN_EVENT_LOSS, event.kind);
    EXPECT_EQ(NX_CAN_LOSS_HARDWARE_LOWER_BOUND, event.flags);
    EXPECT_EQ(1U, event.lost);
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_can_port_read_events(&port, &event, 1U, &count));

    ASSERT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
    EXPECT_FALSE(domain.configured);
    EXPECT_EQ(0U, domain.active_mask);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, &domain));
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
}

TEST_F(Can, PollingCan1KeepsClockUntilFailedFilterWriteIsWithdrawn) {
    constexpr unsigned last = single_banks - 1U;
    const nx_can_filter_t filter = {
        0x124U, 0x7FFU, NX_CAN_STANDARD, 1U, last, 0U, 1U, 0U, false, true};
    auto domain = single_domain(&filter, 1U);
    domain.split = single_banks - 1U;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_can_prepare(&state, &domain));
    EXPECT_EQ(0U, writes);
    EXPECT_EQ(0U, RCC->APB1ENR);

    domain.split = single_banks;
    filter_write_held = true;
    ASSERT_EQ(NX_ERROR_IO, nx_stm32f1_can_prepare(&state, &domain));
    EXPECT_TRUE(domain.retained);
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_CAN1EN);
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_can_prepare(&state, &domain));
    ASSERT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    EXPECT_FALSE(domain.retained);
    EXPECT_EQ(0U, RCC->APB1ENR);
    filter_write_held = false;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, &domain));
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
}

TEST_F(Can, HardwareConfigIsSilentNoIrqAndStandardExtendedFramesRoundTrip) {
    RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    EXPECT_EQ(test_timing, CAN1->BTR);
    EXPECT_EQ(0U, CAN1->IER);
    EXPECT_EQ(CAN_FA1R_FACT0, CAN1->FA1R);
    EXPECT_EQ(0U, CAN1->sFilterRegister[0].FR1 | CAN1->sFilterRegister[0].FR2);
    for (auto format : {NX_CAN_STANDARD, NX_CAN_EXTENDED}) {
        const uint32_t id = format == NX_CAN_STANDARD ? 0x7FFU : 0x1FFFFFFFU;
        ready(format, id);
        ASSERT_EQ(NX_SUCCESS, nx_can_port_submit(&port, &tx));
        EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&tx.base));
        ASSERT_EQ(NX_SUCCESS, nx_can_port_service(&port));
        result(NX_SUCCESS, 8U);
        ready(format, id);
        EXPECT_EQ(NX_ERROR_BUSY, nx_can_port_submit(&port, &tx));
        EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&tx.base));
        nx_can_event_t event{};
        size_t count = 0U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_can_port_read_events(&port, &event, 1U, &count));
        EXPECT_EQ(1U, count);
        EXPECT_EQ(id, event.frame.id);
        EXPECT_EQ(format, event.frame.format);
        EXPECT_EQ(8U, event.frame.dlc);
        EXPECT_EQ(8U, event.frame.data[7]);
        EXPECT_EQ(0U, event.filter_tag);
        EXPECT_NE(0U, event.flags & NX_CAN_FILTER_UNKNOWN);
        EXPECT_EQ(NX_ERROR_EMPTY,
                  nx_can_port_read_events(&port, &event, 1U, &count));
        EXPECT_EQ(0U, count);
    }
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
    EXPECT_EQ(1U, can_resets);
}

TEST_F(Can, ANewArrivalCanKeepFifoCountUnchangedDuringRelease) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    CAN1->RF0R = 1U;
    CAN1->sFIFOMailBox[0].RIR = 0x142U << CAN_RI0R_STID_Pos;
    arriving_id = 0x2A5U;
    nx_can_event_t event{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x142U, event.frame.id);
    EXPECT_EQ(1U, CAN1->RF0R & CAN_RF0R_FMP0);
    ASSERT_EQ(NX_SUCCESS, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x2A5U, event.frame.id);
    EXPECT_EQ(0U, CAN1->RF0R & CAN_RF0R_FMP0);
}

TEST_F(Can, UnacknowledgedFifoReleaseRequiresCloseBeforeAnotherRead) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    CAN1->RF0R = 1U;
    fifo_held = true;
    nx_can_event_t event{};
    size_t count = 0U;
    EXPECT_EQ(NX_ERROR_IO, nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(0U, event.frame.id);
    EXPECT_NE(0U, CAN1->RF0R & CAN_RF0R_RFOM0);
    const unsigned failed_write_count = writes;
    EXPECT_EQ(NX_ERROR_STATE,
              nx_can_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(failed_write_count, writes);
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
}

TEST_F(Can, RejectsExistingCanUsbSharedVectorAndForeignControllerState) {
    constexpr uint32_t gates[] = {RCC_APB1ENR_USBEN, RCC_APB1ENR_CAN1EN};
    for (uint32_t mask : gates) {
        RCC->APB1ENR = mask;
        EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_can_prepare(&state, nullptr));
    }
    RCC->APB1ENR = 0U;
    irq = 1U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_can_prepare(&state, nullptr));
    irq = 0U;
    EXPECT_EQ(0U, writes);
    CAN1->IER = CAN_IER_TMEIE;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_can_prepare(&state, nullptr));
    EXPECT_EQ(CAN_IER_TMEIE, CAN1->IER);
    EXPECT_EQ(0U, RCC->APB1ENR);
}

TEST_F(Can, DeadlineQuarantinesUntilExclusiveHardwareIsWithdrawn) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    immediate = false;
    abort_held = true;
    ready(NX_CAN_STANDARD, 0x123U, 200U);
    ASSERT_EQ(NX_SUCCESS, nx_can_port_submit(&port, &tx));
    now_us = 200U;
    EXPECT_EQ(NX_SUCCESS, nx_can_port_service(&port));
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    now_us += 1001U;
    EXPECT_EQ(NX_SUCCESS, nx_can_port_service(&port));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&tx.base));
    RCC->APB1ENR |= RCC_APB1ENR_USBEN;
    EXPECT_EQ(NX_ERROR_BUSY, nx_can_port_stop(&port));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&tx.base));
    RCC->APB1ENR &= ~static_cast<uint32_t>(RCC_APB1ENR_USBEN);
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    result(NX_ERROR_TIMEOUT, 0U);
    EXPECT_EQ(0U, RCC->APB1ENR);
}

TEST_F(Can, InternalCompletionBeforeCancelWinsAndClearPreservesOtherMailbox) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    ready(NX_CAN_STANDARD, 11U);
    ASSERT_EQ(NX_SUCCESS, nx_can_port_submit(&port, &tx));
    CAN1->TSR |= CAN_TSR_RQCP1;
    EXPECT_EQ(NX_SUCCESS, nx_can_port_cancel(&port, &tx));
    result(NX_SUCCESS, 8U);
    EXPECT_NE(0U, CAN1->TSR & CAN_TSR_RQCP1);
}

TEST_F(Can, UnavailableInitTimeoutRetainsRecoverableGate) {
    init_held = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_stm32f1_can_prepare(&state, nullptr));
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_CAN1EN);
    gate_held = true;
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_can_close(&state));
    gate_held = false;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_can_close(&state));
    EXPECT_EQ(0U, RCC->APB1ENR);
}

TEST_F(Can, FailedLaunchRemainsAcceptedAndSettlesWithoutBorrow) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    ready(NX_CAN_STANDARD, 0x721U);
    launch_held = true;
    EXPECT_EQ(NX_SUCCESS, nx_can_port_submit(&port, &tx));
    result(NX_ERROR_IO, 0U);
    EXPECT_EQ(0U, CAN1->RF0R & CAN_RF0R_FMP0);
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
}

TEST_F(Can, RetiredTxSucceedsEvenWhenItsCompletionLatchCannotBeCleared) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_can_prepare(&state, nullptr));
    ready(NX_CAN_STANDARD, 42U);
    ASSERT_EQ(NX_SUCCESS, nx_can_port_submit(&port, &tx));
    ack_held = true;
    EXPECT_EQ(NX_ERROR_IO, nx_can_port_service(&port));
    result(NX_SUCCESS, 8U);
    EXPECT_EQ(NX_SUCCESS, nx_can_port_stop(&port));
    EXPECT_EQ(0U, RCC->APB1ENR);
}
