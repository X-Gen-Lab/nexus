/**
 * \file dci_test.cpp
 * \brief Exercise the DCI capture owner with independent frame and DMA events
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/dci/dci.h"
#include "gd32f4xx_dci.h"
#include "gd32f4xx_dma.h"
#include "nexus/arch/arch.h"
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>
bool dci_ien[96], dci_pending[96], dci_active[96];
uint8_t dci_prio[96];
namespace {
bool freeze_dma, freeze_cap, pending_reset, inject_clock, freeze_dci_w1c;
nx_time_us_t tick;
unsigned fifo_words, reset_count, late_error;
bool change_bank_on_write, lose_time_on_write, lose_time_on_enable;
uint8_t* const storage = reinterpret_cast<uint8_t*>(0x20000000U);
class Dci : public testing::Test {
  protected:
    nx_gd_dci_t s{};
    nx_dma_memory_region_t memory{0x20000000, 4096,
                                  NX_DMA_MEMORY_WRITE | NX_DMA_MEMORY_READ};
    nx_gd_dci_config_t c{&memory, 1, 8,     1000000, false, false,
                         false,   5, false, false,   0,     0};
    nx_capture_port_t port{&nx_gd_dci_ops, &s};
    nx_capture_request_t q{};
    nx_frame_stream_t f{};
    nx_stream_t stream{};
    nx_stream_slot_t slots[1]{};
    static void SetUpTestSuite() {
        for (auto r :
             std::array<std::array<uintptr_t, 2>, 3>{{{{0x40020000, 0x7000}},
                                                      {{0x50050000, 4096}},
                                                      {{0x20000000, 4096}}}}) {
            auto addr = reinterpret_cast<void*>(r[0]);
            ASSERT_EQ(mmap(addr, r[1], PROT_READ | PROT_WRITE,
                           MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS,
                           -1, 0),
                      addr);
        }
    }
    static void TearDownTestSuite() {
        munmap(reinterpret_cast<void*>(0x40020000U), 0x7000);
        munmap(reinterpret_cast<void*>(0x50050000U), 4096);
        munmap(storage, 4096);
    }
    void SetUp() override {
        std::memset(reinterpret_cast<void*>(0x40020000U), 0, 0x7000);
        std::memset(reinterpret_cast<void*>(0x50050000U), 0, 4096);
        std::memset(storage, 0xcc, 4096);
        std::memset(dci_ien, 0, sizeof(dci_ien));
        std::memset(dci_pending, 0, sizeof(dci_pending));
        std::memset(dci_active, 0, sizeof(dci_active));
        std::memset(dci_prio, 11, sizeof(dci_prio));
        tick = 5;
        fifo_words = reset_count = late_error = 0;
        change_bank_on_write = lose_time_on_write = lose_time_on_enable = false;
        freeze_dma = freeze_cap = pending_reset = inject_clock =
            freeze_dci_w1c = false;
        RCU_CTL = RCU_CTL_IRC16MSTB | RCU_CTL_IRC16MEN;
        RCU_AHB1EN = 7U | RCU_AHB1EN_DMA1EN;
        slots[0].data = storage;
        slots[0].capacity = 64;
        ASSERT_EQ(nx_stream_initialize(&stream, slots, 1), NX_SUCCESS);
        nx_frame_plane_t plane{0, 8, 8, 8};
        nx_frame_layout_t layout{};
        ASSERT_EQ(nx_frame_layout_planar(&plane, 1, &layout), NX_SUCCESS);
        ASSERT_EQ(nx_frame_stream_initialize(&f, &stream, &layout), NX_SUCCESS);
        nx_request_initialize(&q.base);
        ASSERT_EQ(nx_request_prepare(&q.base, 2000), NX_SUCCESS);
        q.destination = &stream;
        q.raw_frame = &f;
        q.storage_bytes = 64;
    }
    void start() {
        ASSERT_EQ(nx_gd_dci_prepare(&s, &c), NX_SUCCESS);
        ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
        EXPECT_EQ(DMA_CH1PADDR(DMA1), DCI_BASE + 0x28U);
        EXPECT_EQ(DMA_CH1CNT(DMA1), 16U);
        EXPECT_EQ(DMA_CH1M0ADDR(DMA1), 0x20000000U);
        EXPECT_EQ((DMA_CH1CTL(DMA1) >> 25U) & 7U, 1U);
        EXPECT_TRUE(dci_ien[78] && dci_ien[57]);
    }
    void frame() {
        DCI_CTL &= ~DCI_CTL_CAP;
        DCI_STAT1 |= DCI_STAT1_EFF;
        nx_gd_dci_irq(&s);
    }
    void dma() {
        for (unsigned i = 0; i < 64; i++)
            storage[i] = static_cast<uint8_t>(i);
        DMA_CH1CNT(DMA1) = 0;
        DMA_CH1CTL(DMA1) &= ~DMA_CHXCTL_CHEN;
        DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << 6U;
        nx_gd_dci_dma_irq(&s);
    }
    void check(nx_result_t expect, size_t count) {
        nx_result_t wire;
        size_t n;
        ASSERT_EQ(nx_request_result(&q.base, &wire, &n), NX_SUCCESS);
        EXPECT_EQ(wire, expect);
        EXPECT_EQ(n, count);
    }
};
} /* namespace */
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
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
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_dsb(void) {
    if (RCU_AHB2RST & RCU_AHB2RST_DCIRST) {
        pending_reset = true;
        reset_count++;
        std::memset(reinterpret_cast<void*>(0x50050000U), 0, 4096);
        fifo_words = 0;
    }
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return tick;
}
extern "C" uint32_t gd_dci_read(volatile uint32_t* p) {
    if (p == &DCI_STAT0) {
        if (fifo_words)
            DCI_STAT0 |= DCI_STAT0_FV;
        else
            DCI_STAT0 &= ~DCI_STAT0_FV;
    }
    if (p == &DCI_DATA && fifo_words)
        fifo_words--;
    if (p == &DMA_CH1M0ADDR(DMA1) && inject_clock && *p == 0) {
        inject_clock = false;
        RCU_AHB1EN &= ~RCU_AHB1EN_DMA1EN;
        return 0;
    }
    return *p;
}
extern "C" void gd_dci_write(volatile uint32_t* p, uint32_t v) {
    if (lose_time_on_enable && p == &DMA_CH1CTL(DMA1) &&
        (v & DMA_CHXCTL_CHEN)) {
        lose_time_on_enable = false;
        tick = NX_DEADLINE_NEVER;
    }
    if (lose_time_on_write && p == &DMA_CH1M0ADDR(DMA1) && v &&
        (DMA_CH1CTL(DMA1) & DMA_CHXCTL_CHEN)) {
        lose_time_on_write = false;
        tick = NX_DEADLINE_NEVER;
    }
    if (change_bank_on_write &&
        (p == &DMA_CH1M0ADDR(DMA1) || p == &DMA_CH1M1ADDR(DMA1)) && v &&
        (DMA_CH1CTL(DMA1) & DMA_CHXCTL_CHEN)) {
        change_bank_on_write = false;
        DMA_CH1CTL(DMA1) ^= DMA_CHXCTL_MBS;
        DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << 6U;
    }
    if (p == &DMA_CH1M0ADDR(DMA1) && v == 0 && late_error) {
        if (late_error == 1)
            DCI_STAT1 |= DCI_STAT1_ESEF;
        else
            DMA_INTF0(DMA1) |= DMA_INTF_TAEIF << 6U;
        late_error = 0;
    }
    if (p == &DCI_INTC) {
        if (!freeze_dci_w1c)
            DCI_STAT1 &= ~v;
        return;
    }
    if (p == &DMA_INTC0(DMA1)) {
        DMA_INTF0(DMA1) &= ~v;
        return;
    }
    if (p == &DMA_CH1CTL(DMA1) && freeze_dma && (*p & DMA_CHXCTL_CHEN))
        return;
    if (p == &DCI_CTL && freeze_cap && (*p & DCI_CTL_CAP) && !(v & DCI_CTL_CAP))
        return;
    *p = v;
}
TEST_F(Dci, DmaFirstDoesNotPublishUntilCameraFrameAndAllSourcesRelease) {
    GPIO_CTL(GPIOA) = 0x12345678;
    auto initial = GPIO_CTL(GPIOA);
    start();
    dma();
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    frame();
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 64);
    nx_stream_block_t b;
    ASSERT_EQ(nx_stream_acquire(&stream, &b), NX_SUCCESS);
    EXPECT_EQ(b.data[63], 63U);
    EXPECT_EQ(DMA_CH1M0ADDR(DMA1), 0U);
    EXPECT_FALSE(dci_ien[78] || dci_ien[57]);
    ASSERT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), initial);
    EXPECT_EQ(dci_prio[57], 11U);
    EXPECT_EQ(b.data[63], 63U);
    EXPECT_EQ(nx_stream_release(&stream, &b), NX_SUCCESS);
}
TEST_F(Dci, FrameFirstShortImageAndFifoOverrunPublishNothing) {
    start();
    frame();
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    tick = 2001;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_ERROR_TIMEOUT, 0);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    ASSERT_EQ(nx_request_prepare(&q.base, 4000), NX_SUCCESS);
    ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
    frame();
    dma();
    fifo_words = 1;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_ERROR_OVERFLOW, 0);
    EXPECT_EQ(fifo_words, 0U);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci, StuckDmaBlocksBothCancellationAndExclusiveCameraReset) {
    start();
    freeze_dma = freeze_cap = true;
    EXPECT_EQ(nx_capture_port_cancel(&port, &q), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    EXPECT_EQ(nx_capture_port_recover(&port), NX_ERROR_BUSY);
    EXPECT_EQ(reset_count, 0U);
    freeze_dma = false;
    EXPECT_EQ(nx_capture_port_recover(&port), NX_SUCCESS);
    EXPECT_TRUE(pending_reset);
    check(NX_ERROR_CANCELLED, 0);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci, ClockLossAtLastAddressReadRetainsTheFrameUntilVerified) {
    start();
    frame();
    dma();
    inject_clock = true;
    EXPECT_EQ(nx_capture_port_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    EXPECT_NE(s.active, nullptr);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 64);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci, UnalignedRowsAndDmaInaccessibleOrOverlappingStorageNeverArm) {
    ASSERT_EQ(nx_gd_dci_prepare(&s, &c), NX_SUCCESS);
    f.layout.planes[0].row_bytes = f.layout.planes[0].stride = 2;
    f.layout.planes[0].rows = 32;
    EXPECT_EQ(nx_capture_port_snapshot(&port, &q), NX_ERROR_INVALID);
    f.layout.planes[0] = {0, 8, 8, 8};
    slots[0].data = reinterpret_cast<uint8_t*>(0x10000000U);
    EXPECT_EQ(nx_capture_port_snapshot(&port, &q), NX_ERROR_PERMISSION);
    slots[0].data = reinterpret_cast<uint8_t*>(&q);
    EXPECT_NE(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
    EXPECT_EQ(DMA_CH1M0ADDR(DMA1), 0U);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_READY);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci,
       FrameInterruptPrecedesTheLastDmaWriteAndAStalledVectorRetainsTheLoan) {
    start();
    frame();
    ASSERT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_ACTIVE);
    dma();
    dci_active[57] = true;
    EXPECT_EQ(nx_capture_port_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    dci_active[57] = false;
    ASSERT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 64);
    ASSERT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci, RawOverrunAndDmaAccessExceptionBothAbortWithoutPublishing) {
    ASSERT_EQ(nx_gd_dci_prepare(&s, &c), NX_SUCCESS);
    for (bool dma_error : {false, true}) {
        if (dma_error) {
            ASSERT_EQ(nx_request_prepare(&q.base, 2000), NX_SUCCESS);
        }
        ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
        if (dma_error) {
            DMA_INTF0(DMA1) |= DMA_INTF_TAEIF << 6U;
            nx_gd_dci_dma_irq(&s);
        } else {
            DCI_STAT1 |= DCI_STAT1_OVRF;
            nx_gd_dci_irq(&s);
        }
        EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
        check(NX_ERROR_IO, 0);
        EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    }
    ASSERT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}

TEST_F(Dci, UnclearableFrameEventPreventsBothColdArmAndPublication) {
    ASSERT_EQ(nx_gd_dci_prepare(&s, &c), NX_SUCCESS);
    freeze_dci_w1c = true;
    DCI_STAT1 = DCI_STAT1_EFF;
    EXPECT_EQ(nx_capture_port_snapshot(&port, &q), NX_ERROR_BUSY);
    EXPECT_EQ(DCI_CTL & DCI_CTL_CAP, 0U);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_READY);
    if (s.active)
        return;
    DCI_STAT1 = 0;
    freeze_dci_w1c = false;
    ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
    freeze_dci_w1c = true;
    frame();
    dma();
    EXPECT_EQ(nx_capture_port_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    freeze_dci_w1c = false;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 64);
}
TEST_F(Dci,
       ReplacedChannelAddressOrRequestSelectorPreservesForeignPendingFlags) {
    start();
    auto address = DMA_CH1M0ADDR(DMA1), ctl = DMA_CH1CTL(DMA1);
    for (bool selector : {false, true}) {
        DMA_CH1M0ADDR(DMA1) = selector ? address : address + 128U;
        DMA_CH1CTL(DMA1) = selector ? (ctl ^ (1U << 25U)) : ctl;
        DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << 6U;
        nx_gd_dci_dma_irq(&s);
        EXPECT_NE(DMA_INTF0(DMA1) & (DMA_INTF_FTFIF << 6U), 0U);
        EXPECT_EQ(nx_capture_port_cancel(&port, &q), NX_ERROR_BUSY);
        EXPECT_EQ(nx_capture_port_recover(&port), NX_ERROR_BUSY);
        EXPECT_NE(DMA_INTF0(DMA1) & (DMA_INTF_FTFIF << 6U), 0U);
        EXPECT_EQ(reset_count, 0U);
    }
    DMA_CH1M0ADDR(DMA1) = address;
    DMA_CH1CTL(DMA1) = ctl;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_ERROR_CANCELLED, 0);
}
TEST_F(Dci, JpegFinalDmaWordsWaitForDrainedFifoAndSurviveLateCleanupRetry) {
    c.jpeg = true;
    q.raw_frame = nullptr;
    start();
    EXPECT_NE(DCI_CTL & DCI_CTL_JM, 0U);
    frame();
    fifo_words = 1;
    DMA_CH1CNT(DMA1) = 15;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_ACTIVE);
    fifo_words = 0;
    DMA_CH1CNT(DMA1) = 14;
    storage[0] = 0xff;
    storage[1] = 0xd8;
    storage[2] = 1;
    storage[3] = 0xff;
    storage[4] = 0xd9;
    storage[5] = storage[6] = storage[7] = 0;
    inject_clock = true;
    EXPECT_EQ(nx_capture_port_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 8);
    nx_stream_block_t b{};
    ASSERT_EQ(nx_stream_acquire(&stream, &b), NX_SUCCESS);
    EXPECT_EQ(b.length, 8U);
    EXPECT_EQ(b.data[4], 0xd9);
    EXPECT_EQ(b.data[7], 0U);
    EXPECT_EQ(nx_stream_release(&stream, &b), NX_SUCCESS);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}
TEST_F(Dci, JpegZeroOrInsufficientCapacityNeverPublishesAnImage) {
    c.jpeg = true;
    q.raw_frame = nullptr;
    start();
    frame();
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_ERROR_IO, 0);
    ASSERT_EQ(nx_request_prepare(&q.base, 2000), NX_SUCCESS);
    ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
    dma();
    fifo_words = 1;
    frame();
    EXPECT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_ERROR_OVERFLOW, 0);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
}

TEST_F(Dci, ErrorsArrivingAtFinalAddressWithdrawalAbortBothImageEncodings) {
    for (unsigned kind : {1U, 2U}) {
        c.jpeg = kind == 2U;
        q.raw_frame = c.jpeg ? nullptr : &f;
        ASSERT_EQ(nx_gd_dci_prepare(&s, &c), NX_SUCCESS);
        ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
        frame();
        dma();
        late_error = kind;
        (void)nx_capture_port_service(&port);
        if (s.active)
            (void)nx_capture_port_service(&port);
        check(NX_ERROR_IO, 0);
        EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
        ASSERT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
        if (slots[0].state != NX_STREAM_SLOT_FREE) {
            nx_stream_block_t block{};
            ASSERT_EQ(nx_stream_acquire(&stream, &block), NX_SUCCESS);
            ASSERT_EQ(nx_stream_release(&stream, &block), NX_SUCCESS);
        }
        ASSERT_EQ(nx_request_prepare(&q.base, 2000), NX_SUCCESS);
    }
}
TEST_F(Dci, FiniteFramesUseFreeSlotsAndRetainPrefixAcrossBackpressureTimeout) {
    nx_gd_dci_frames_t series{};
    nx_capture_port_t camera{&nx_gd_dci_frames_ops, &series};
    ASSERT_EQ(nx_gd_dci_frames_prepare(&series, &c), NX_SUCCESS);
    nx_capture_frames_request_t frames{};
    nx_request_initialize(&frames.base);
    ASSERT_EQ(nx_request_prepare(&frames.base, 2000), NX_SUCCESS);
    frames.destination = &stream;
    frames.raw_frame = &f;
    frames.storage_bytes = 64;
    frames.frame_count = 2;
    ASSERT_EQ(nx_capture_port_start_frames(&camera, &frames), NX_SUCCESS);
    EXPECT_NE(DCI_CTL & DCI_CTL_CAP, 0U);
    frame();
    dma();
    ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&frames.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(DCI_CTL & DCI_CTL_CAP, 0U);
    nx_stream_block_t retained{};
    ASSERT_EQ(nx_stream_acquire(&stream, &retained), NX_SUCCESS);
    EXPECT_EQ(retained.data[63], 63U);
    tick = 2001;
    ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
    size_t prefix;
    nx_result_t wire;
    ASSERT_EQ(nx_request_result(&frames.base, &wire, &prefix), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_TIMEOUT);
    EXPECT_EQ(prefix, 1U);
    ASSERT_EQ(nx_gd_dci_frames_close(&series), NX_SUCCESS);
    EXPECT_EQ(retained.data[63], 63U);
    EXPECT_EQ(nx_stream_release(&stream, &retained), NX_SUCCESS);
}
TEST_F(Dci,
       FiniteJpegSessionJoinsEachImageAndQuarantinesACancelledSecondFrame) {
    nx_gd_dci_frames_t series{};
    nx_capture_port_t camera{&nx_gd_dci_frames_ops, &series};
    c.jpeg = true;
    ASSERT_EQ(nx_gd_dci_frames_prepare(&series, &c), NX_SUCCESS);
    nx_capture_frames_request_t frames{};
    nx_request_initialize(&frames.base);
    ASSERT_EQ(nx_request_prepare(&frames.base, 2000), NX_SUCCESS);
    frames.destination = &stream;
    frames.storage_bytes = 64;
    frames.frame_count = 2;
    ASSERT_EQ(nx_capture_port_start_frames(&camera, &frames), NX_SUCCESS);
    frame();
    DMA_CH1CNT(DMA1) = 13;
    ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
    nx_stream_block_t block{};
    ASSERT_EQ(nx_stream_acquire(&stream, &block), NX_SUCCESS);
    EXPECT_EQ(block.length, 12U);
    ASSERT_EQ(nx_stream_release(&stream, &block), NX_SUCCESS);
    ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
    EXPECT_NE(DCI_CTL & DCI_CTL_CAP, 0U);
    freeze_dma = true;
    EXPECT_EQ(nx_capture_port_stop(&camera), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&frames.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_gd_dci_frames_close(&series), NX_ERROR_BUSY);
    freeze_dma = false;
    EXPECT_EQ(nx_capture_port_stop(&camera), NX_SUCCESS);
    size_t prefix;
    nx_result_t wire;
    ASSERT_EQ(nx_request_result(&frames.base, &wire, &prefix), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_CANCELLED);
    EXPECT_EQ(prefix, 1U);
    EXPECT_EQ(nx_gd_dci_frames_close(&series), NX_SUCCESS);
}
TEST_F(Dci, ThreeCompletedFramesHaveThreeIndependentConsumerLoans) {
    nx_gd_dci_frames_t series{};
    nx_capture_port_t camera{&nx_gd_dci_frames_ops, &series};
    ASSERT_EQ(nx_gd_dci_frames_prepare(&series, &c), NX_SUCCESS);
    nx_capture_frames_request_t frames{};
    nx_request_initialize(&frames.base);
    ASSERT_EQ(nx_request_prepare(&frames.base, 2000), NX_SUCCESS);
    frames.destination = &stream;
    frames.raw_frame = &f;
    frames.frame_count = 3;
    frames.storage_bytes = 64;
    ASSERT_EQ(nx_capture_port_start_frames(&camera, &frames), NX_SUCCESS);
    for (unsigned i = 0; i < 3U; i++) {
        ASSERT_NE(DCI_CTL & DCI_CTL_CAP, 0U);
        frame();
        dma();
        storage[0] = static_cast<uint8_t>(i + 1);
        ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
        nx_stream_block_t b{};
        ASSERT_EQ(nx_stream_acquire(&stream, &b), NX_SUCCESS);
        ASSERT_EQ(b.length, 64U);
        EXPECT_EQ(b.data[0], i + 1U);
        ASSERT_EQ(nx_stream_release(&stream, &b), NX_SUCCESS);
        ASSERT_EQ(nx_capture_port_service(&camera), NX_SUCCESS);
    }
    nx_result_t wire;
    size_t prefix;
    ASSERT_EQ(nx_request_result(&frames.base, &wire, &prefix), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(prefix, 3U);
    EXPECT_EQ(nx_gd_dci_frames_close(&series), NX_SUCCESS);
}
TEST_F(Dci, PublicStopJoinsEachSnapshotWhilePlatformCloseEndsAdmission) {
    start();
    ASSERT_EQ(nx_capture_port_stop(&port), NX_SUCCESS);
    check(NX_ERROR_CANCELLED, 0);
    ASSERT_EQ(nx_request_prepare(&q.base, 2000), NX_SUCCESS);
    ASSERT_EQ(nx_capture_port_snapshot(&port, &q), NX_SUCCESS);
    frame();
    dma();
    ASSERT_EQ(nx_capture_port_service(&port), NX_SUCCESS);
    check(NX_SUCCESS, 64);
    ASSERT_EQ(nx_gd_dci_close(&s), NX_SUCCESS);
    EXPECT_EQ(nx_capture_port_snapshot(&port, &q), NX_ERROR_STATE);
}

namespace {
struct Blocks {
    nx_gd_dci_blocks_t s{};
    nx_gd_dci_config_t c;
    nx_capture_port_t port{&nx_gd_dci_blocks_ops, &s};
    nx_stream_t stream{};
    nx_stream_slot_t slots[4]{};
    explicit Blocks(nx_gd_dci_config_t cfg, bool jpeg = false) : c(cfg) {
        c.continuous = true;
        c.jpeg = jpeg;
        c.max_gap_us = 100;
        c.frame_divisor = 1;
        c.pixel_clock_hz = 100000;
        for (unsigned i = 0; i < 4; i++) {
            slots[i].data = storage + i * 256;
            slots[i].capacity = 256;
        }
    }
    void start(size_t count = 4) {
        ASSERT_EQ(nx_stream_initialize(&stream, slots, count), NX_SUCCESS);
        ASSERT_EQ(nx_gd_dci_blocks_prepare(&s, &c), NX_SUCCESS);
        ASSERT_EQ(nx_capture_port_start_blocks(&port, &stream), NX_SUCCESS);
        EXPECT_EQ(DCI_CTL & DCI_CTL_SNAP, 0U);
        EXPECT_NE(DMA_CH1CTL(DMA1) & DMA_CHXCTL_SBMEN, 0U);
        EXPECT_EQ(DMA_CH1M1ADDR(DMA1), 0x20000100U);
    }
    void boundary(uint8_t value) {
        uint32_t dest = (DMA_CH1CTL(DMA1) & DMA_CHXCTL_MBS)
                            ? DMA_CH1M1ADDR(DMA1)
                            : DMA_CH1M0ADDR(DMA1);
        std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(dest)),
                    value, 256);
        DMA_CH1CTL(DMA1) ^= DMA_CHXCTL_MBS;
        DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << 6U;
        nx_gd_dci_blocks_irq(&s);
    }
};
} /* namespace */
TEST_F(Dci,
       ContinuousSwitchBufferDetachesEachBankBeforePublishingOpaqueBlocks) {
    for (bool jpeg : {false, true}) {
        Blocks b{c, jpeg};
        b.start();
        for (unsigned i = 0; i < 6; i++) {
            b.boundary(static_cast<uint8_t>(i + 1));
            tick += 40;
            ASSERT_EQ(nx_capture_port_service(&b.port), NX_SUCCESS);
            nx_stream_block_t result{};
            ASSERT_EQ(nx_stream_acquire(&b.stream, &result), NX_SUCCESS);
            EXPECT_NE(reinterpret_cast<uintptr_t>(result.data),
                      DMA_CH1M0ADDR(DMA1));
            EXPECT_NE(reinterpret_cast<uintptr_t>(result.data),
                      DMA_CH1M1ADDR(DMA1));
            EXPECT_EQ(result.length, 256U);
            EXPECT_EQ(result.data[255], i + 1);
            ASSERT_EQ(nx_stream_release(&b.stream, &result), NX_SUCCESS);
        }
        EXPECT_EQ(nx_capture_port_stop(&b.port), NX_SUCCESS);
        EXPECT_EQ(b.stream.outstanding, 0U);
        ASSERT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
    }
}
TEST_F(Dci, ContinuousCaptureNeedsAnObservableServiceWindowBeforeAdmission) {
    Blocks b{c};
    ASSERT_EQ(nx_stream_initialize(&b.stream, b.slots, 4), NX_SUCCESS);
    ASSERT_EQ(nx_gd_dci_blocks_prepare(&b.s, &b.c), NX_SUCCESS);
    tick = NX_DEADLINE_NEVER;
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream), NX_ERROR_STATE);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(DMA_CH1CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    EXPECT_EQ(DCI_CTL & DCI_CTL_CAP, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}

TEST_F(Dci, FailedClockAfterDmaArmingKeepsBothLoansWithoutStartingCapture) {
    Blocks b{c};
    ASSERT_EQ(nx_stream_initialize(&b.stream, b.slots, 4), NX_SUCCESS);
    ASSERT_EQ(nx_gd_dci_blocks_prepare(&b.s, &b.c), NX_SUCCESS);
    lose_time_on_enable = true;
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream), NX_ERROR_IO);
    EXPECT_EQ(DCI_CTL & DCI_CTL_CAP, 0U);
    EXPECT_EQ(b.stream.outstanding, 2U);
    freeze_dma = true;
    EXPECT_EQ(nx_capture_port_stop(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(b.stream.outstanding, 2U);
    freeze_dma = false;
    EXPECT_EQ(nx_capture_port_stop(&b.port), NX_SUCCESS);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}

TEST_F(Dci, MissingTimeBeforeOrDuringBankReplacementCannotPublishAChunk) {
    for (bool during : {false, true}) {
        Blocks b{c, during};
        tick = NX_DEADLINE_NEVER - 50U;
        ASSERT_NO_FATAL_FAILURE(b.start());
        b.boundary(0x55);
        if (during)
            lose_time_on_write = true;
        else
            tick = NX_DEADLINE_NEVER;
        freeze_dma = true;
        EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_BUSY);
        EXPECT_EQ(b.stream.outstanding, during ? 3U : 2U);
        EXPECT_GE(b.stream.losses, 1U);
        nx_stream_block_t invalid{};
        EXPECT_EQ(nx_stream_acquire(&b.stream, &invalid), NX_ERROR_EMPTY);
        freeze_dma = false;
        EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_OVERFLOW);
        EXPECT_EQ(b.stream.outstanding, 0U);
        EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
    }
}

TEST_F(Dci,
       NoSpareBlockAndMissedServiceAreExplicitLossWithoutConsumerOverwrite) {
    for (bool delayed : {false, true}) {
        Blocks b{c};
        b.start(3);
        b.boundary(0x55);
        ASSERT_EQ(nx_capture_port_service(&b.port), NX_SUCCESS);
        nx_stream_block_t held{};
        ASSERT_EQ(nx_stream_acquire(&b.stream, &held), NX_SUCCESS);
        if (delayed)
            tick += 101;
        else
            b.boundary(0x22);
        EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_OVERFLOW);
        EXPECT_EQ(held.data[0], 0x55U);
        EXPECT_GE(b.stream.losses, 1U);
        EXPECT_EQ(b.stream.outstanding, 1U);
        ASSERT_EQ(nx_stream_release(&b.stream, &held), NX_SUCCESS);
        ASSERT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
    }
}
TEST_F(
    Dci,
    InactiveBankSwitchDuringReplacementRetainsThreeLoansUntilDmaReallyStops) {
    Blocks b{c};
    b.start();
    b.boundary(1);
    change_bank_on_write = true;
    freeze_dma = true;
    EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(b.stream.outstanding, 3U);
    EXPECT_TRUE(b.s.replacement_live);
    EXPECT_GE(b.stream.losses, 1U);
    EXPECT_EQ(nx_capture_port_recover(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(reset_count, 0U);
    freeze_dma = false;
    EXPECT_EQ(nx_capture_port_recover(&b.port), NX_SUCCESS);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_TRUE(pending_reset);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}
TEST_F(Dci,
       UnsafeObservationBudgetAndReassignedRunningBankDoNotLeakPermissions) {
    Blocks b{c};
    b.c.pixel_clock_hz = 1000000;
    ASSERT_EQ(nx_stream_initialize(&b.stream, b.slots, 4), NX_SUCCESS);
    ASSERT_EQ(nx_gd_dci_blocks_prepare(&b.s, &b.c), NX_SUCCESS);
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream),
              NX_ERROR_INVALID);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
    Blocks active{c};
    active.start();
    uint32_t a = DMA_CH1M1ADDR(DMA1);
    DMA_CH1M1ADDR(DMA1) = a + 4U;
    DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << 6U;
    nx_gd_dci_blocks_irq(&active.s);
    EXPECT_NE(DMA_INTF0(DMA1) & (DMA_INTF_FTFIF << 6U), 0U);
    EXPECT_EQ(nx_capture_port_stop(&active.port), NX_ERROR_BUSY);
    EXPECT_EQ(active.stream.outstanding, 2U);
    DMA_CH1M1ADDR(DMA1) = a;
    EXPECT_EQ(nx_capture_port_stop(&active.port), NX_SUCCESS);
    EXPECT_EQ(active.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&active.s), NX_SUCCESS);
}
TEST_F(Dci, InvalidSlotTableIsRejectedBeforeReadingCapacityOrReserving) {
    Blocks b{c};
    ASSERT_EQ(nx_gd_dci_blocks_prepare(&b.s, &b.c), NX_SUCCESS);
    b.stream.count = 4;
    b.stream.slots = reinterpret_cast<nx_stream_slot_t*>(
        reinterpret_cast<uint8_t*>(b.slots) + 1U);
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream),
              NX_ERROR_INVALID);
    b.stream.slots = reinterpret_cast<nx_stream_slot_t*>(&b.s);
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream),
              NX_ERROR_INVALID);
    b.stream.slots = b.slots;
    b.stream.count = SIZE_MAX;
    EXPECT_EQ(nx_capture_port_start_blocks(&b.port, &b.stream),
              NX_ERROR_INVALID);
    EXPECT_EQ(DMA_CH1M0ADDR(DMA1), 0U);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}
TEST_F(Dci, FifoReconfigurationPreservesForeignFlagsAndAllBorrowedBlocks) {
    Blocks b{c};
    b.start();
    DMA_CH1FCTL(DMA1) |= DMA_CHXFCTL_MDMEN;
    DMA_INTF0(DMA1) |= DMA_INTF_TAEIF << 6U;
    nx_gd_dci_blocks_irq(&b.s);
    EXPECT_NE(DMA_INTF0(DMA1) & (DMA_INTF_TAEIF << 6U), 0U);
    EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(b.stream.outstanding, 2U);
    DMA_CH1FCTL(DMA1) &= ~DMA_CHXFCTL_MDMEN;
    EXPECT_EQ(nx_capture_port_service(&b.port), NX_ERROR_IO);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}
TEST_F(Dci, RestartedChannelDuringAddressWithdrawalPreventsBlockReturn) {
    Blocks b{c};
    b.start();
    const uint32_t live_plan = DMA_CH1CTL(DMA1);
    inject_clock = true;
    EXPECT_EQ(nx_capture_port_stop(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(b.stream.outstanding, 2U);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    DMA_CH1CTL(DMA1) = live_plan;
    EXPECT_EQ(nx_capture_port_stop(&b.port), NX_ERROR_BUSY);
    EXPECT_EQ(b.stream.outstanding, 2U);
    EXPECT_EQ(DMA_CH1CTL(DMA1), live_plan);
    DMA_CH1CTL(DMA1) = 0U;
    EXPECT_EQ(nx_capture_port_stop(&b.port), NX_SUCCESS);
    EXPECT_EQ(b.stream.outstanding, 0U);
    EXPECT_EQ(nx_gd_dci_blocks_close(&b.s), NX_SUCCESS);
}
