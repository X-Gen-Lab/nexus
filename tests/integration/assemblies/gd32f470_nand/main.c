/**
 * \file            main.c
 * \brief           Read raw NAND page and spare bytes through an EXMC bank1
 * reference \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static nx_nand_request_t page;
static uint8_t data[2048], spare[64], oob_only[64];
static uint32_t codes[4];
static bool read_page(const nx_nand_port_t* nand) {
    nx_nand_status_t status;
    nx_nand_ecc_format_t format;
    uint8_t id[5];
    const nx_nand_geometry_t* g = nx_nand_geometry(nand);
    if (!g || g->page_bytes != sizeof(data) ||
        nx_nand_id(nand, id, sizeof(id)) != NX_SUCCESS || id[0] != 0xefU ||
        id[1] != 0xf1U || nx_nand_status(nand, &status) != NX_SUCCESS ||
        !status.write_protected || !status.ready ||
        nx_nand_ecc_format(nand, &format) != NX_SUCCESS ||
        format.encoding != NX_NAND_ECC_GD32_EXMC_RAW32 ||
        format.step_bytes != 512U)
        return false;
    nx_time_us_t deadline;
    nx_request_initialize(&page.base);
    if (nx_deadline_finite_after(nx_time_now_us(), 10000, &deadline) !=
            NX_SUCCESS ||
        nx_nand_prepare(&page, deadline) != NX_SUCCESS)
        return false;
    page.page = 0x1234;
    page.operation = NX_NAND_PROGRAM_PAGE;
    if (nx_nand_submit(nand, &page) != NX_ERROR_UNSUPPORTED)
        return false;
    page.operation = NX_NAND_READ_PAGE;
    page.data = data;
    page.bytes = sizeof(data);
    page.oob = spare;
    page.oob_bytes = sizeof(spare);
    page.ecc = codes;
    page.ecc_count = 4;
    if (nx_nand_submit(nand, &page) != NX_SUCCESS)
        return false;
    for (unsigned i = 0;
         i < 200000U && nx_request_state(&page.base) != NX_REQUEST_SETTLED;
         ++i) {
        nx_result_t r = nx_nand_service(nand);
        if (r != NX_SUCCESS && r != NX_ERROR_BUSY)
            return false;
    }
    nx_result_t result;
    size_t bytes;
    return nx_request_result(&page.base, &result, &bytes) == NX_SUCCESS &&
           result == NX_SUCCESS && bytes == sizeof(data) + sizeof(spare);
}
static bool read_or_cancel_oob(const nx_nand_port_t* nand, bool cancel) {
    nx_time_us_t deadline;
    if (nx_deadline_finite_after(nx_time_now_us(), 10000, &deadline) !=
            NX_SUCCESS ||
        nx_nand_prepare(&page, deadline) != NX_SUCCESS)
        return false;
    page.operation = NX_NAND_READ_OOB;
    page.page = 65535U;
    page.oob = oob_only;
    page.oob_bytes = sizeof(oob_only);
    if (nx_nand_submit(nand, &page) != NX_SUCCESS ||
        (cancel && nx_nand_cancel(nand, &page) != NX_SUCCESS))
        return false;
    for (unsigned i = 0;
         i < 200000U && nx_request_state(&page.base) != NX_REQUEST_SETTLED;
         ++i) {
        nx_result_t r = nx_nand_service(nand);
        if (r != NX_SUCCESS && r != NX_ERROR_BUSY)
            return false;
    }
    nx_result_t cause;
    size_t n;
    return nx_request_result(&page.base, &cause, &n) == NX_SUCCESS &&
           cause == (cancel ? NX_ERROR_CANCELLED : NX_SUCCESS) &&
           n == (cancel ? 0U : sizeof(oob_only));
}
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_MEMORY);
    const nx_nand_port_t* nand = nx_factory_nand_ref(NX_NAND_REF_MEDIA);
    bool ok = nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
              read_page(nand) && read_or_cancel_oob(nand, false) &&
              read_or_cancel_oob(nand, true);
    nx_result_t stopped = NX_ERROR_BUSY;
    for (unsigned i = 0; i < 10000U && stopped == NX_ERROR_BUSY; ++i)
        stopped = nx_nand_stop(nand);
    if (stopped != NX_SUCCESS)
        return 3;
    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 2;
}
