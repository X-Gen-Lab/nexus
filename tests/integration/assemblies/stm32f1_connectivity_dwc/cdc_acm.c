/**
 * \file            cdc_acm.c
 * \brief           Bind official CDC ACM to the exact F107 Device profile.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "cdc_acm.h"
#include "stm32f1xx_hal_pcd.h"
#include "usbd_cdc.h"
#include "usbd_ctlreq.h"

static nx_st_usb_device_stack_t s_nx_stack;
static USBD_CDC_HandleTypeDef s_nx_class;
static bool s_nx_reserved;
static bool s_nx_prime;
static bool s_nx_notify;
static uint8_t s_nx_bytes[CDC_DATA_FS_MAX_PACKET_SIZE];
static uint8_t s_nx_coding[7] = {0x00U, 0xC2U, 0x01U, 0U, 0U, 0U, 8U};
static uint8_t s_nx_reply[2];
/* Class SerialState has a two-byte status field. This echo has no UART pins. */
static uint8_t s_nx_serial_state[10] = {0xA1U, 0x20U, 0U, 0U, 0U,
                                        0U,    2U,    0U, 0U, 0U};

static void* allocate(USBD_HandleTypeDef* pdev, size_t bytes) {
    if (pdev != &s_nx_stack.middleware || s_nx_reserved ||
        bytes != sizeof(s_nx_class))
        return NULL;
    s_nx_reserved = true;
    return &s_nx_class;
}

static void release(USBD_HandleTypeDef* pdev, void* storage) {
    if (pdev == &s_nx_stack.middleware && storage == &s_nx_class) {
        s_nx_reserved = false;
        s_nx_prime = false;
        s_nx_notify = false;
    }
}

/** \brief Defer the class's eager receive until SET_CONFIGURATION is ACKed. */
static USBD_StatusTypeDef prepare_out(USBD_HandleTypeDef* pdev, uint8_t address,
                                      uint8_t* data, uint32_t size) {
    if (pdev == &s_nx_stack.middleware && s_nx_stack.latest.control_pending &&
        address == CDC_OUT_EP && data == s_nx_bytes &&
        size == sizeof(s_nx_bytes)) {
        s_nx_prime = true;
        return USBD_OK;
    }
    return USBD_LL_PrepareReceive(pdev, address, data, size);
}

/* Compile the locked source. Its HAL-specific DataIn remains unreferenced. */
#define USBD_malloc(size) allocate(pdev, (size))
#define USBD_free(data)   release(pdev, (data))
#define USBD_LL_PrepareReceive(pdev, address, data, size)                      \
    prepare_out((pdev), (address), (data), (size))
#include "usbd_cdc.c"
#undef USBD_LL_PrepareReceive
#undef USBD_free
#undef USBD_malloc

/** \brief Preserve the official ZLP and completion sequence without a PCD. */
static uint8_t data_in(USBD_HandleTypeDef* pdev, uint8_t number) {
    if (pdev != &s_nx_stack.middleware || !s_nx_reserved)
        return USBD_FAIL;
    if (number == (CDC_CMD_EP & 15U))
        return USBD_OK;
    if (number != (CDC_IN_EP & 15U))
        return USBD_FAIL;
    USBD_EndpointTypeDef* endpoint = &pdev->ep_in[number];
    if (endpoint->maxpacket == 0U)
        return USBD_FAIL;
    if (endpoint->total_length != 0U &&
        endpoint->total_length % endpoint->maxpacket == 0U) {
        endpoint->total_length = 0U;
        return (uint8_t)USBD_LL_Transmit(pdev, CDC_IN_EP, NULL, 0U);
    }
    s_nx_class.TxState = 0U;
    s_nx_prime = true;
    return USBD_OK;
}

/** \brief Class control payloads and standard interface replies stay alive. */
static uint8_t setup(USBD_HandleTypeDef* pdev, USBD_SetupReqTypedef* request) {
    const uint8_t type = request->bmRequest & USB_REQ_TYPE_MASK;
    if (type == USB_REQ_TYPE_CLASS && request->wIndex == 0U) {
        if ((request->bRequest == CDC_GET_LINE_CODING &&
             request->bmRequest == 0xA1U && request->wValue == 0U &&
             request->wLength == sizeof(s_nx_coding)) ||
            (request->bRequest == CDC_SET_LINE_CODING &&
             request->bmRequest == 0x21U && request->wValue == 0U &&
             request->wLength == sizeof(s_nx_coding)) ||
            (request->bRequest == CDC_SET_CONTROL_LINE_STATE &&
             request->bmRequest == 0x21U && request->wValue <= 3U &&
             request->wLength == 0U))
            return USBD_CDC_Setup(pdev, request);
    } else if (type == USB_REQ_TYPE_STANDARD && request->wIndex < 2U) {
        if (request->bRequest == USB_REQ_GET_INTERFACE &&
            request->wLength == 1U)
            return (uint8_t)USBD_CtlSendData(pdev, s_nx_reply, 1U);
        if (request->bRequest == USB_REQ_GET_STATUS && request->wLength == 2U)
            return (uint8_t)USBD_CtlSendData(pdev, s_nx_reply, 2U);
        if (request->bRequest == USB_REQ_SET_INTERFACE &&
            request->wValue == 0U && request->wLength == 0U)
            return USBD_OK;
    }
    USBD_CtlError(pdev, request);
    return USBD_FAIL;
}

/** \brief Reject a short line-coding packet without changing class values. */
static uint8_t control_data_out(USBD_HandleTypeDef* pdev) {
    if (s_nx_class.CmdOpCode == CDC_SET_LINE_CODING &&
        USBD_LL_GetRxDataSize(pdev, 0U) != sizeof(s_nx_coding)) {
        s_nx_class.CmdOpCode = 0xFFU;
        USBD_CtlError(pdev, &pdev->request);
        return USBD_FAIL;
    }
    return USBD_CDC_EP0_RxReady(pdev);
}

static int8_t interface_init(void) {
    s_nx_notify = true;
    return (int8_t)USBD_CDC_SetRxBuffer(&s_nx_stack.middleware, s_nx_bytes);
}

static int8_t interface_deinit(void) {
    return 0;
}

static int8_t line_control(uint8_t command, uint8_t* bytes, uint16_t length) {
    if (length == sizeof(s_nx_coding)) {
        if (command == CDC_GET_LINE_CODING)
            memcpy(bytes, s_nx_coding, sizeof(s_nx_coding));
        else if (command == CDC_SET_LINE_CODING)
            memcpy(s_nx_coding, bytes, sizeof(s_nx_coding));
    }
    return 0;
}

static int8_t receive(uint8_t* bytes, uint32_t* length) {
    USBD_HandleTypeDef* device = &s_nx_stack.middleware;
    (void)USBD_CDC_SetTxBuffer(device, bytes, *length);
    return (int8_t)USBD_CDC_TransmitPacket(device);
}

static USBD_CDC_ItfTypeDef s_nx_interface = {
    .Init = interface_init,
    .DeInit = interface_deinit,
    .Control = line_control,
    .Receive = receive,
};

/* Fixture VID/PID are deliberately unassigned. */
static uint8_t s_nx_descriptor[18] = {18U, 1U, 0U, 2U, 2U, 0U, 0U, 64U, 0U,
                                      0U,  0U, 0U, 0U, 1U, 0U, 0U, 0U,  1U};
static uint8_t* descriptor(USBD_SpeedTypeDef speed, uint16_t* length) {
    (void)speed;
    *length = sizeof(s_nx_descriptor);
    return s_nx_descriptor;
}

nx_result_t nx_test_f107_cdc_start(const nx_usb_device_profile_t* profile,
                                   const nx_usb_activation_port_t* activation) {
    static nx_st_usb_device_stack_config_t config;
    static nx_st_usb_device_slot_t slots[5];
    _Alignas(4) static uint8_t staging[5][64];
    static const USBD_DescriptorsTypeDef descriptors = {
        .GetDeviceDescriptor = descriptor,
    };
    static const USBD_ClassTypeDef selected = {
        .Init = USBD_CDC_Init,
        .DeInit = USBD_CDC_DeInit,
        .Setup = setup,
        .EP0_RxReady = control_data_out,
        .DataIn = data_in,
        .DataOut = USBD_CDC_DataOut,
        .GetFSConfigDescriptor = USBD_CDC_GetFSCfgDesc,
    };
    if (s_nx_stack.config != NULL)
        return NX_ERROR_BUSY;
    config = (nx_st_usb_device_stack_config_t){
        .profile = profile,
        .activation = activation,
        .slots = slots,
        .slot_count = 5U,
        .transfer_timeout_us = 1000000U,
        .class_context = &s_nx_interface,
    };
    for (size_t i = 0U; i < 5U; ++i)
        slots[i] = (nx_st_usb_device_slot_t){.storage = staging[i],
                                             .capacity = sizeof(staging[i])};
    return nx_st_usb_device_stack_initialize(&s_nx_stack, &config, &descriptors,
                                             &selected);
}

nx_result_t nx_test_f107_cdc_step(void) {
    const nx_result_t result = nx_st_usb_device_stack_step(&s_nx_stack);
    if (result != NX_SUCCESS || s_nx_stack.latest.control_pending ||
        s_nx_stack.latest.suspended ||
        s_nx_stack.middleware.dev_state != USBD_STATE_CONFIGURED)
        return result;
    /* The bridge owns accepted intents even while the hardware is BUSY. */
    if (s_nx_prime) {
        s_nx_prime = false;
        if (USBD_LL_PrepareReceive(&s_nx_stack.middleware, CDC_OUT_EP,
                                   s_nx_bytes, sizeof(s_nx_bytes)) == USBD_FAIL)
            return NX_ERROR_IO;
    }
    if (s_nx_notify) {
        s_nx_notify = false;
        if (USBD_LL_Transmit(&s_nx_stack.middleware, CDC_CMD_EP,
                             s_nx_serial_state,
                             sizeof(s_nx_serial_state)) == USBD_FAIL)
            return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}

nx_result_t nx_test_f107_cdc_stop(void) {
    return nx_st_usb_device_stack_close(&s_nx_stack);
}
