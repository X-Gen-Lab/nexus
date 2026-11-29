/**
 * \file            st_echo.c
 * \brief           Send and verify one packet through the real ST Host Core.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "st_echo.h"
#include "usbh_ioreq.h"
#include "usbh_pipes.h"

enum { VENDOR_CLASS = 0xFFU, ECHO = 0x5AU };
enum { SUBMIT_OUT, WAIT_OUT, SUBMIT_IN, WAIT_IN, DONE };

static USBH_StatusTypeDef initialize(USBH_HandleTypeDef* host) {
    nx_test_st_host_echo_t* state = host->pActiveClass->pData;
    const USBH_InterfaceDescTypeDef* interface =
        &host->device.CfgDesc.Itf_Desc[0];
    if (host->device.speed != USBH_SPEED_FULL ||
        host->device.CfgDesc.bNumInterfaces != 1U ||
        interface->bAlternateSetting != 0U || interface->bNumEndpoints != 2U)
        return USBH_FAIL;
    uint8_t addresses[2] = {0};
    for (size_t i = 0U; i < 2U; ++i) {
        const USBH_EpDescTypeDef* ep = &interface->Ep_Desc[i];
        const unsigned direction = ep->bEndpointAddress >> 7U;
        if (ep->bmAttributes != USBH_EP_BULK ||
            ep->wMaxPacketSize != sizeof(state->buffer) ||
            (ep->bEndpointAddress & 0x0FU) == 0U || addresses[direction] != 0U)
            return USBH_FAIL;
        addresses[direction] = ep->bEndpointAddress;
    }
    for (size_t i = 0U; i < 2U; ++i) {
        const uint8_t id = USBH_AllocPipe(host, addresses[i]);
        if (id == UINT8_MAX)
            return USBH_FAIL;
        state->pipes[i] = id;
        if (USBH_LL_OpenPipe(host, id, addresses[i], host->device.address,
                             USBH_SPEED_FULL, USBH_EP_BULK,
                             sizeof(state->buffer)) != USBH_OK)
            return USBH_FAIL;
        state->opened |= (uint8_t)(1U << i);
    }
    state->phase = SUBMIT_OUT;
    state->result = NX_ERROR_BUSY;
    state->buffer[0] = ECHO;
    return USBH_OK;
}

static USBH_StatusTypeDef deinitialize(USBH_HandleTypeDef* host) {
    nx_test_st_host_echo_t* state = host->pActiveClass->pData;
    for (size_t i = 0U; i < 2U; ++i) {
        const uint8_t mask = (uint8_t)(1U << i);
        const uint8_t pipe = state->pipes[i];
        if (pipe == UINT8_MAX)
            continue;
        if ((state->opened & mask) != 0U) {
            const USBH_StatusTypeDef result = USBH_LL_ClosePipe(host, pipe);
            if (result != USBH_OK)
                return result;
        }
        (void)USBH_FreePipe(host, pipe);
        state->opened &= (uint8_t)~mask;
        state->pipes[i] = UINT8_MAX;
    }
    return USBH_OK;
}

static USBH_StatusTypeDef requests(USBH_HandleTypeDef* host) {
    (void)host;
    return USBH_OK;
}

static USBH_StatusTypeDef process(USBH_HandleTypeDef* host) {
    nx_test_st_host_echo_t* state = host->pActiveClass->pData;
    if (state->phase == DONE)
        return USBH_OK;
    const uint8_t direction = state->phase >= SUBMIT_IN ? 1U : 0U;
    const uint8_t pipe = state->pipes[direction];
    if (state->phase == SUBMIT_OUT || state->phase == SUBMIT_IN) {
        const USBH_StatusTypeDef result = USBH_LL_SubmitURB(
            host, pipe, direction, USBH_EP_BULK, USBH_PID_DATA, state->buffer,
            direction != 0U ? sizeof(state->buffer) : 1U, 0U);
        if (result == USBH_OK)
            ++state->phase;
        if (result == USBH_FAIL) {
            state->result = NX_ERROR_IO;
            state->phase = DONE;
        }
        return result;
    }
    const USBH_URBStateTypeDef status = USBH_LL_GetURBState(host, pipe);
    if (status == USBH_URB_NOTREADY) {
        --state->phase;
        return USBH_BUSY;
    }
    if (status == USBH_URB_IDLE)
        return USBH_BUSY;
    if (status != USBH_URB_DONE || USBH_LL_GetLastXferSize(host, pipe) != 1U ||
        (direction != 0U && state->buffer[0] != ECHO)) {
        state->result = NX_ERROR_IO;
        state->phase = DONE;
        return USBH_FAIL;
    }
    ++state->phase;
    if (direction != 0U) {
        state->result = NX_SUCCESS;
        state->phase = DONE;
    }
    return USBH_OK;
}

USBH_ClassTypeDef nx_test_st_host_echo(nx_test_st_host_echo_t* state) {
    *state = (nx_test_st_host_echo_t){.pipes = {UINT8_MAX, UINT8_MAX},
                                      .result = NX_ERROR_BUSY};
    return (USBH_ClassTypeDef){.Name = "Nexus Bulk echo",
                               .ClassCode = VENDOR_CLASS,
                               .Init = initialize,
                               .DeInit = deinitialize,
                               .Requests = requests,
                               .BgndProcess = process,
                               .pData = state};
}
