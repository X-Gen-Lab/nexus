/**
 * \file            ipa_test.cpp
 * \brief           Observe the real GD32 image owner and SPL over SRAM/MMIO
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_ipa.h"
#include "gd32f4xx_rcu.h"
#if defined(NX_GD_IPA_LOOKUP)
#include "nexus/soc/gd32_ipa_l8.h"
#endif
#include "ipa.h"
#include "nexus/arch/arch.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>
namespace {
bool hold_stop, live, fault_on_clear, gate_on_clear, keep_address;
uint64_t now;
constexpr uintptr_t base = 0x20000000U;
#if defined(NX_GD_IPA_LOOKUP)
volatile uint32_t* const lut =
    reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(IPA) + 0x400U);
bool corrupt_lut, corrupt_scrub, issue_lac, gate_during_table,
    timeout_during_table;
#endif
class Ipa : public ::testing::Test {
  protected:
    std::array<void*, 4> maps{};
    nx_gd_ipa_state_t state{};
    nx_image_port_t port{&nx_gd_ipa_ops, &state};
    nx_image_request_t request{};
    uint16_t* src = reinterpret_cast<uint16_t*>(base + 128U);
    uint16_t* dst = reinterpret_cast<uint16_t*>(base + 512U);
    void SetUp() override {
        size_t i = 0;
        for (uintptr_t address :
             {base, uintptr_t(IPA), uintptr_t(RCU_BASE & ~0xfffU),
              uintptr_t(0xe000e000U)}) {
            maps[i] = mmap(
                reinterpret_cast<void*>(address), 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            ASSERT_NE(maps[i++], MAP_FAILED);
        }
#if defined(NX_GD_IPA_LOOKUP)
        corrupt_lut = corrupt_scrub = issue_lac = gate_during_table =
            timeout_during_table = false;
#endif
        live = true;
        hold_stop = fault_on_clear = gate_on_clear = keep_address = false;
        now = 100;
        nx_request_initialize(&request.base);
        std::fill_n(dst - 1, 32, static_cast<uint16_t>(0xbeefU));
    }
    void TearDown() override {
        for (void* m : maps)
            if (m && m != MAP_FAILED)
                munmap(m, 4096);
    }
    nx_image_operation_t op(nx_image_kind_t kind) {
        nx_image_operation_t op{};
        op.kind = kind;
        op.width = 3;
        op.height = 2;
        op.destination = {dst, 16, 10, NX_IMAGE_RGB565};
        if (kind == NX_IMAGE_FILL)
            op.fill_value = 0x1234;
        else
            op.foreground = {src, 18, 12, NX_IMAGE_RGB565};
        return op;
    }
    void submit(nx_image_operation_t op) {
        ASSERT_EQ(nx_image_prepare(&request, &op, now + 40U), NX_SUCCESS);
        ASSERT_EQ(nx_image_port_submit(&port, &request), NX_SUCCESS);
    }
    void result(nx_result_t expect, size_t n) {
        nx_result_t actual = NX_ERROR_STATE;
        size_t bytes = 88;
        EXPECT_EQ(nx_request_result(&request.base, &actual, &bytes),
                  NX_SUCCESS);
        EXPECT_EQ(actual, expect);
        EXPECT_EQ(bytes, n);
    }
};
#if defined(NX_GD_IPA_COMPOSE)
/* Decode the programmed buses, source offsets and lane formats independently
 * of the submitted public operation. */
uint32_t source_pixel(uint32_t address, uint32_t control, uint32_t skip,
                      unsigned width, unsigned x, unsigned y) {
#if defined(NX_GD_IPA_LOOKUP)
    if ((control & 0xfU) == 5U) {
        const auto index = *reinterpret_cast<const uint8_t*>(
            static_cast<uintptr_t>(address) + y * (width + skip) + x);
        return lut[index];
    }
#endif
    const bool rgb565 = (control & 0xfU) == 2U;
    unsigned bytes = rgb565 ? 2U : 4U;
    uint32_t v = 0U;
    std::memcpy(&v,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(
                    address + bytes * (y * (width + skip) + x))),
                bytes);
    if (rgb565) {
        unsigned r = (v >> 11) & 31U, g = (v >> 5) & 63U, b = v & 31U;
        v = 0xff000000U | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) |
            (b << 3 | b >> 2);
    }
    unsigned mode = (control >> 16) & 3U, alpha = v >> 24;
    if (mode == 1)
        alpha = control >> 24;
    if (mode == 2)
        alpha = alpha * (control >> 24) / 255U;
    return (v & 0xffffffU) | (alpha << 24);
}
uint32_t blend_argb(uint32_t f, uint32_t b) {
    unsigned af = f >> 24, ab = b >> 24, back = ab - af * ab / 255U,
             alpha = af + back;
    uint32_t v = alpha << 24;
    if (alpha)
        for (unsigned shift : {0U, 8U, 16U})
            v |= ((((f >> shift) & 255U) * af + ((b >> shift) & 255U) * back) /
                  alpha)
                 << shift;
    return v;
}
#endif
void emulate_rows(unsigned rows) {
    ASSERT_NE(IPA_CTL & IPA_CTL_TEN, 0U);
    unsigned width = IPA_IMS >> 16, height = IPA_IMS & 0xffffU;
    unsigned pixel = IPA_DPCTL == IPA_DPF_RGB565 ? 2U : 4U;
    for (unsigned y = 0; y < std::min(rows, height); ++y)
        for (unsigned x = 0; x < width; ++x) {
            uintptr_t dest = IPA_DMADDR + pixel * (y * (width + IPA_DLOFF) + x);
            uint32_t value = IPA_DPV;
            if ((IPA_CTL & IPA_CTL_PFCM) == IPA_FGTODE) {
                uintptr_t source =
                    IPA_FMADDR + pixel * (y * (width + IPA_FLOFF) + x);
                std::memcpy(&value, reinterpret_cast<void*>(source), pixel);
            }
#if defined(NX_GD_IPA_COMPOSE)
            if ((IPA_CTL & IPA_CTL_PFCM) == IPA_FGTODE_PF_CONVERT ||
                (IPA_CTL & IPA_CTL_PFCM) == IPA_FGBGTODE) {
                value =
                    source_pixel(IPA_FMADDR, IPA_FPCTL, IPA_FLOFF, width, x, y);
                if ((IPA_CTL & IPA_CTL_PFCM) == IPA_FGBGTODE)
                    value =
                        blend_argb(value, source_pixel(IPA_BMADDR, IPA_BPCTL,
                                                       IPA_BLOFF, width, x, y));
                if (pixel == 2U)
                    value = ((value >> 8) & 0xf800U) |
                            ((value >> 5) & 0x07e0U) | ((value >> 3) & 31U);
            }
#endif
            std::memcpy(reinterpret_cast<void*>(dest), &value, pixel);
        }
    IPA_INTF |= rows >= height ? IPA_INTF_FTFIF : IPA_INTF_TAEIF;
    if (rows >= height)
        IPA_CTL &= ~static_cast<uint32_t>(IPA_CTL_TEN);
}
TEST_F(Ipa, StridedFillThenCopyPreservePaddingAndBothGuardPixels) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 12);
    for (int i = -1; i < 10; ++i)
        EXPECT_EQ(dst[i],
                  (i >= 0 && i <= 2) || (i >= 5 && i <= 7) ? 0x1234U : 0xbeefU);
    for (unsigned i = 0; i < 10; ++i)
        src[i] = static_cast<uint16_t>(i + 20U);
    submit(op(NX_IMAGE_COPY));
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 12);
    EXPECT_EQ(dst[0], 20U);
    EXPECT_EQ(dst[5], 26U);
    EXPECT_EQ(dst[7], 28U);
    EXPECT_EQ(dst[3], 0xbeefU);
    EXPECT_EQ(dst[8], 0xbeefU);
    EXPECT_EQ(IPA_DMADDR, 0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, BusFaultAndHeldStopKeepBorrowUntilHardwareWithdraws) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    emulate_rows(1);
    hold_stop = true;
    EXPECT_NE(nx_image_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    now += 9U;
    EXPECT_NE(nx_image_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(nx_gd_ipa_close(&state), NX_SUCCESS);
    EXPECT_NE(IPA_DMADDR, 0U);
    EXPECT_NE(RCU_AHB1EN & RCU_AHB1EN_IPAEN, 0U);
    hold_stop = false;
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_IO, 0U);
    EXPECT_EQ(dst[0], 0x1234U);
    EXPECT_EQ(dst[5], 0xbeefU);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa,
       RejectsTcmOutOfBankStrideOffsetAndUnavailableConversionsBeforeStart) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto bad = op(NX_IMAGE_FILL);
    for (uintptr_t address : {uintptr_t(0x10000000), uintptr_t(0x2001bffe),
                              uintptr_t(0x20000001)}) {
        bad.destination.data = reinterpret_cast<void*>(address);
        ASSERT_EQ(nx_image_prepare(&request, &bad, now + 100U), NX_SUCCESS);
        EXPECT_NE(nx_image_port_submit(&port, &request), NX_SUCCESS);
        EXPECT_EQ(IPA_CTL & IPA_CTL_TEN, 0U);
    }
    bad = op(NX_IMAGE_FILL);
    bad.height = 1;
    bad.destination.stride_bytes = 0x8008U;
    ASSERT_EQ(nx_image_prepare(&request, &bad, now + 100U), NX_SUCCESS);
    EXPECT_NE(nx_image_port_submit(&port, &request), NX_SUCCESS);
    nx_image_constraints_t caps{};
    EXPECT_EQ(nx_image_port_query(&port, NX_IMAGE_COPY, NX_IMAGE_ARGB8888,
                                  NX_IMAGE_RGB565, NX_IMAGE_RGB565, &caps),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, MissingTimeCannotLeaveACancelledTransferDraining) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    hold_stop = true;
    now = NX_DEADLINE_NEVER;
    ASSERT_EQ(nx_image_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_image_port_service(&port), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(IPA_DMADDR, 0U);
    EXPECT_NE(nx_gd_ipa_close(&state), NX_SUCCESS);
    hold_stop = false;
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}

TEST_F(Ipa, ExhaustedGraceCannotReleaseAnUnclearedOutputAddress) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    emulate_rows(2);
    keep_address = true;
    now = NX_DEADLINE_NEVER - 8U;
    EXPECT_EQ(nx_image_port_service(&port), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(IPA_DMADDR, 0U);
    keep_address = false;
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 12U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}

TEST_F(Ipa, TimeoutAndCancelReturnZeroAfterVerifiedStop) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    now += 41;
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_TIMEOUT, 0U);
    submit(op(NX_IMAGE_COPY));
    EXPECT_EQ(nx_image_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, ClockLossDuringFinalClearCannotProveBufferWithdrawal) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    emulate_rows(2);
    gate_on_clear = true;
    EXPECT_EQ(nx_image_port_service(&port), NX_ERROR_IO);
    ASSERT_EQ(RCU_AHB1EN & RCU_AHB1EN_IPAEN, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(state.active, &request.base);
    EXPECT_NE(nx_gd_ipa_close(&state), NX_SUCCESS);
    RCU_AHB1EN |= RCU_AHB1EN_IPAEN;
    keep_address = true;
    EXPECT_NE(nx_image_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    keep_address = false;
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 12U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}

TEST_F(Ipa, LastBusFaultSurvivesFlagAcknowledgeAndRetainsZeroValidBytes) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    submit(op(NX_IMAGE_FILL));
    emulate_rows(2);
    fault_on_clear = true;
    (void)nx_image_port_service(&port);
    if (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
        EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    }
    result(NX_ERROR_IO, 0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, ArgbCopyUsesWholePixelsAndRejectsBorrowedClockOrStuckAddress) {
    RCU_AHB1EN = RCU_AHB1EN_IPAEN;
    EXPECT_EQ(nx_gd_ipa_admit(&state), NX_ERROR_BUSY);
    RCU_AHB1EN = 0U;
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto* words = reinterpret_cast<uint32_t*>(src);
    auto* target = reinterpret_cast<uint32_t*>(dst);
    words[0] = 0xabcdef01U;
    words[1] = 0x12345678U;
    words[3] = 0x05566778U;
    words[4] = 0xff112233U;
    auto job = op(NX_IMAGE_COPY);
    job.width = 2;
    job.height = 2;
    job.foreground = {words, 20, 12, NX_IMAGE_ARGB8888};
    job.destination = {target, 24, 16, NX_IMAGE_ARGB8888};
    submit(job);
    emulate_rows(2);
    keep_address = true;
    EXPECT_NE(nx_image_port_service(&port), NX_SUCCESS);
    now += 10U;
    EXPECT_NE(nx_image_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    keep_address = false;
    EXPECT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 16U);
    EXPECT_EQ(target[0], words[0]);
    EXPECT_EQ(target[1], words[1]);
    EXPECT_EQ(target[4], words[3]);
    EXPECT_EQ(target[5], words[4]);
    EXPECT_EQ(target[2], 0xbeefbeefU);
    EXPECT_EQ(target[3], 0xbeefbeefU);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
#if defined(NX_GD_IPA_COMPOSE)
TEST_F(Ipa, ConversionExpandsChannelMsbsAndTruncatesTo565AcrossStrides) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    nx_image_constraints_t c{};
    ASSERT_EQ(nx_image_port_query(&port, NX_IMAGE_CONVERT, NX_IMAGE_RGB565,
                                  NX_IMAGE_RGB565, NX_IMAGE_ARGB8888, &c),
              NX_SUCCESS);
    src[0] = 0x8410;
    src[1] = 0x07e0;
    src[4] = 0xffff;
    src[5] = 0x001f;
    auto* rgba = reinterpret_cast<uint32_t*>(dst);
    auto operation = op(NX_IMAGE_COPY);
    operation.kind = NX_IMAGE_CONVERT;
    operation.width = operation.height = 2;
    operation.foreground = {src, 12, 8, NX_IMAGE_RGB565};
    operation.destination = {rgba, 20, 12, NX_IMAGE_ARGB8888};
    submit(operation);
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 16);
    EXPECT_EQ(rgba[0], 0xff848284U);
    EXPECT_EQ(rgba[1], 0xff00ff00U);
    EXPECT_EQ(rgba[2], 0xbeefbeefU);
    EXPECT_EQ(rgba[3], UINT32_MAX);
    EXPECT_EQ(rgba[4], 0xff0000ffU);
    rgba[0] = 0x1285c7edU;
    rgba[1] = 0x7f070503U;
    operation.foreground = {rgba, 20, 12, NX_IMAGE_ARGB8888};
    operation.destination = {src, 12, 8, NX_IMAGE_RGB565};
    submit(operation);
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 8);
    EXPECT_EQ(src[0], 0x863dU);
    EXPECT_EQ(src[1], 0x20U);
    EXPECT_EQ(src[4], 0xffffU);
    EXPECT_EQ(src[5], 0x001fU);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(
    Ipa,
    BlendsSeparateSourceAlphaAndRejectsUnprovableOpaqueOutputOrForeignBackground) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    nx_image_constraints_t c{};
    ASSERT_EQ(nx_image_port_query(&port, NX_IMAGE_BLEND, NX_IMAGE_ARGB8888,
                                  NX_IMAGE_ARGB8888, NX_IMAGE_ARGB8888, &c),
              NX_SUCCESS);
    auto* fg = reinterpret_cast<uint32_t*>(src);
    auto* back = reinterpret_cast<uint32_t*>(base + 768U);
    auto* output = reinterpret_cast<uint32_t*>(dst);
    fg[0] = 0x80ff0000U;
    back[0] = 0xff0000ffU;
    nx_image_operation_t job{};
    job.kind = NX_IMAGE_BLEND;
    job.width = job.height = 1;
    job.foreground = {fg, 4, 4, NX_IMAGE_ARGB8888};
    job.background = {back, 4, 4, NX_IMAGE_ARGB8888};
    job.destination = {output, 4, 4, NX_IMAGE_ARGB8888};
    job.foreground_alpha = 255;
    job.background_alpha = 255;
    job.foreground_alpha_mode = NX_IMAGE_ALPHA_MULTIPLY;
    job.background_alpha_mode = NX_IMAGE_ALPHA_REPLACE;
    submit(job);
    emulate_rows(1);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 4);
    EXPECT_EQ(*output, 0xff80007fU);
    EXPECT_EQ(IPA_BMADDR, 0U);
    job.destination = {dst, 2, 2, NX_IMAGE_RGB565};
    job.background_alpha = 0;
    ASSERT_EQ(nx_image_prepare(&request, &job, now + 50), NX_SUCCESS);
    EXPECT_EQ(nx_image_port_submit(&port, &request), NX_ERROR_UNSUPPORTED);
    job.foreground_alpha_mode = NX_IMAGE_ALPHA_REPLACE;
    job.background.data = reinterpret_cast<const void*>(0x10000000U);
    ASSERT_EQ(nx_image_prepare(&request, &job, now + 50), NX_SUCCESS);
    EXPECT_EQ(nx_image_port_submit(&port, &request), NX_ERROR_INVALID);
    job.background.data = back;
    submit(job);
    emulate_rows(1);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 2);
    EXPECT_EQ(dst[0], 0xf800U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
#endif
#if defined(NX_GD_IPA_LOOKUP)
TEST_F(Ipa, IndexedColorsCrossRowsAndReplaceTheEntirePreviousPalette) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto* pal = reinterpret_cast<uint32_t*>(base + 2048U);
    auto* indices = reinterpret_cast<uint8_t*>(src);
    std::fill_n(pal, 256, 0xff001122U);
    pal[0] = 0xff000000U;
    pal[255] = 0x80abcdefU;
    indices[0] = 255;
    indices[1] = 0;
    indices[4] = 2;
    indices[5] = 255;
    auto* out = reinterpret_cast<uint32_t*>(dst);
    nx_gd32_ipa_l8_t job{
        indices, 6, 4, pal, 256, {out, 20, 12, NX_IMAGE_ARGB8888}, 2, 2};
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    EXPECT_EQ(IPA_INTF & IPA_INTF_LLFIF, 0U);
    EXPECT_EQ(IPA_FPCTL & IPA_FPCTL_FLLEN, 0U);
    pal[255] = 0xff00ff00U;
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 16);
    EXPECT_EQ(out[0], 0x80abcdefU);
    EXPECT_EQ(out[1], 0xff000000U);
    EXPECT_EQ(out[2], 0xbeefbeefU);
    EXPECT_EQ(out[3], 0xff001122U);
    EXPECT_EQ(out[4], 0x80abcdefU);
    job.destination = {dst, 10, 6, NX_IMAGE_RGB565};
    pal[2] = 0xff0000ffU;
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    emulate_rows(2);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 8);
    EXPECT_EQ(dst[0], 0x07e0U);
    EXPECT_EQ(dst[1], 0U);
    EXPECT_EQ(dst[3], 0x001fU);
    EXPECT_EQ(dst[4], 0x07e0U);
    ASSERT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
    EXPECT_EQ(lut[0], 0U);
    EXPECT_EQ(lut[2], 0U);
    EXPECT_EQ(lut[255], 0U);
}
TEST_F(Ipa, TornPaletteOrConflictNeverStartsPixelsAndRetryReplacesAllEntries) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto* pal = reinterpret_cast<uint32_t*>(base + 2048U);
    std::fill_n(pal, 256, 0xff110000U);
    auto* indices = reinterpret_cast<uint8_t*>(src);
    indices[0] = 255;
    nx_gd32_ipa_l8_t job{indices, 1, 1, pal, 256, {dst, 2, 2, NX_IMAGE_RGB565},
                         1,       1};
    for (bool conflict : {false, true}) {
        corrupt_lut = !conflict;
        issue_lac = conflict;
        ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
                  NX_SUCCESS);
        EXPECT_EQ(IPA_CTL & IPA_CTL_TEN, 0U);
        ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
        result(NX_ERROR_IO, 0);
        EXPECT_EQ(dst[0], 0xbeefU);
        corrupt_lut = issue_lac = false;
    }
    pal[255] = 0xffff0000U;
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    EXPECT_EQ(nx_gd32_ipa_l8_cancel(&port, &request.base), NX_SUCCESS);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_CANCELLED, 0);
    corrupt_scrub = true;
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_ERROR_IO);
    EXPECT_NE(RCU_AHB1EN & RCU_AHB1EN_IPAEN, 0U);
    corrupt_scrub = false;
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, IncompleteTableAliasingAndWrongClockRejectWithoutPaletteWrites) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto* pal = reinterpret_cast<uint32_t*>(base + 2048U);
    nx_gd32_ipa_l8_t job{reinterpret_cast<uint8_t*>(src), 1, 1, pal, 255,
                         {dst, 2, 2, NX_IMAGE_RGB565},    1, 1};
    EXPECT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_ERROR_INVALID);
    job.palette_entries = 256;
    job.destination.data = pal;
    EXPECT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_ERROR_INVALID);
    job.destination.data = dst;
    live = false;
    EXPECT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_ERROR_STATE);
    live = true;
    EXPECT_EQ(lut[0], 0U);
    EXPECT_EQ(IPA_CTL, 0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
TEST_F(Ipa, ClockLossDuringTableLoadQuarantinesAndTimeoutAllowsAFreshTable) {
    ASSERT_EQ(nx_gd_ipa_prepare(&state, 8U), NX_SUCCESS);
    auto* pal = reinterpret_cast<uint32_t*>(base + 2048U);
    std::fill_n(pal, 256, 0xff00ff00U);
    auto* ix = reinterpret_cast<uint8_t*>(src);
    ix[0] = 255U;
    nx_gd32_ipa_l8_t job{ix, 1, 1, pal, 256, {dst, 2, 2, NX_IMAGE_RGB565},
                         1,  1};
    gate_during_table = true;
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    EXPECT_EQ(IPA_CTL & IPA_CTL_TEN, 0U);
    EXPECT_EQ(nx_image_port_service(&port), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(nx_gd_ipa_close(&state), NX_SUCCESS);
    RCU_AHB1EN |= RCU_AHB1EN_IPAEN;
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_STATE, 0U);
    timeout_during_table = true;
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    EXPECT_EQ(IPA_CTL & IPA_CTL_TEN, 0U);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_ERROR_TIMEOUT, 0);
    ASSERT_EQ(nx_gd32_ipa_l8_submit(&port, &request.base, &job, now + 40U),
              NX_SUCCESS);
    emulate_rows(1);
    ASSERT_EQ(nx_image_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 2);
    EXPECT_EQ(dst[0], 0x07e0U);
    EXPECT_EQ(nx_gd_ipa_close(&state), NX_SUCCESS);
}
#endif
} /* namespace */
extern "C" bool nx_gd32_system_ready(void) {
    return live;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {0};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" void nx_arch_dsb(void) {
#if defined(NX_GD_IPA_LOOKUP)
    if (gate_during_table && lut[255]) {
        RCU_AHB1EN &= ~static_cast<uint32_t>(RCU_AHB1EN_IPAEN);
        gate_during_table = false;
    }
    if (timeout_during_table && lut[255]) {
        now += 41U;
        timeout_during_table = false;
    }
    if (corrupt_lut && lut[255]) {
        lut[255] ^= 1U;
        corrupt_lut = false;
    }
    if (issue_lac && lut[255]) {
        IPA_INTF |= IPA_INTF_LACIF;
        issue_lac = false;
    }
    if (corrupt_scrub && !lut[17])
        lut[17] = 1U;
#endif
    if (IPA_INTC) {
        if (fault_on_clear) {
            IPA_INTF |= IPA_INTF_TAEIF;
            fault_on_clear = false;
        }
        IPA_INTF &= ~IPA_INTC;
        IPA_INTC = 0;
        if (gate_on_clear) {
            RCU_AHB1EN &= ~static_cast<uint32_t>(RCU_AHB1EN_IPAEN);
            gate_on_clear = false;
        }
    }
    if (keep_address && !IPA_DMADDR)
        IPA_DMADDR = base + 512U;
    if ((IPA_CTL & IPA_CTL_TST) && !hold_stop)
        IPA_CTL &= ~static_cast<uint32_t>(IPA_CTL_TST | IPA_CTL_TEN);
}
