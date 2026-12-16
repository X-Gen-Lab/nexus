/**
 * \file            main.c
 * \brief           F407 software chassis fixture with inactive drive output
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_config.h"
#if defined(NEXUS_BACKEND_FREERTOS)
#include "FreeRTOS.h"
#include "nexus/os/storage.h"
#include "task.h"
#endif

/** \brief Report one raw modulo count and one raw ADC sample, little endian. */
static nx_result_t sample_and_report(void) {
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 20000U, &deadline);
    nx_encoder_sample_t position;
    if (result == NX_SUCCESS) {
        result = nx_encoder_read(nx_binding_position, &position);
    }
    uint16_t raw;
    size_t count;
    if (result == NX_SUCCESS) {
        result =
            nx_adc_port_sample(nx_binding_sense, &raw, 1U, deadline, &count);
    }
    if (result != NX_SUCCESS || count != 1U) {
        return result == NX_SUCCESS ? NX_ERROR_IO : result;
    }

    const uint8_t bytes[] = {(uint8_t)position.count,
                             (uint8_t)(position.count >> 8U), (uint8_t)raw,
                             (uint8_t)(raw >> 8U)};
    nx_uart_tx_request_t request;
    nx_request_initialize(&request.base);
    result = nx_uart_tx_prepare(&request, bytes, sizeof(bytes), deadline);
    if (result == NX_SUCCESS) {
        result = nx_uart_port_submit(nx_binding_console, &request);
    }
    if (result != NX_SUCCESS) {
        return result;
    }

    /* The task owns both stack objects until the transport really settles.
     * Even a failed drain cannot authorize returning from this frame. */
    do {
        (void)nx_uart_port_service(nx_binding_console);
    } while (nx_request_result(&request.base, &result, &count) != NX_SUCCESS);
    return result == NX_SUCCESS && count != sizeof(bytes) ? NX_ERROR_IO
                                                          : result;
}

/** \brief Keep the operation and both withdrawal results distinct. */
static volatile nx_result_t operation, drive_stop, wheel_stop;

/** \brief Exercise a single feedback cycle with no motion command. */
static void feedback(void* context) {
    (void)context;
    nx_pwm_state_t drive;
    nx_result_t result = nx_pwm_port_state(nx_binding_drive, &drive);
    if (result == NX_SUCCESS) {
        result = nx_pwm_port_set(nx_binding_drive, drive.period_ticks, 0U);
    }
    if (result == NX_SUCCESS) {
        result = nx_pwm_port_start(nx_binding_drive);
    }
    if (result == NX_SUCCESS) {
        result = nx_encoder_start(nx_binding_position);
    }
    operation = result == NX_SUCCESS ? sample_and_report() : result;
    nx_result_t wheel = nx_encoder_stop(nx_binding_position);
    nx_result_t pwm = nx_pwm_port_stop(nx_binding_drive);
    wheel_stop = wheel;
    drive_stop = pwm;
    /* Preserve the initial failures. Only the original owner may retry. */
    while (wheel != NX_SUCCESS || pwm != NX_SUCCESS) {
        if (wheel != NX_SUCCESS) {
            wheel = nx_encoder_stop(nx_binding_position);
        }
        if (pwm != NX_SUCCESS) {
            pwm = nx_pwm_port_stop(nx_binding_drive);
        }
    }
#if defined(NEXUS_BACKEND_FREERTOS)
    /* No joiner exists. Even an unexpected resume must not repeat the cycle
     * or release the permanent task's stack and control block. */
    for (;;) {
        vTaskSuspend(NULL);
    }
#endif
}

#if defined(NEXUS_BACKEND_FREERTOS)
static nx_permanent_task_t task;
NX_OS_STACK_DEFINE(stack, 2048U);
static volatile nx_result_t creation;

/** \brief Task storage and the platform clock remain live for the scheduler. */
static void bootstrap(void* context) {
    (void)context;
    creation = nx_permanent_task_start(&task, "feedback", stack, sizeof(stack),
                                       1U, feedback, NULL);
}
#endif

/** \brief Retain the initial result and ownership through the final retry. */
static nx_result_t withdraw(void) {
    const nx_result_t first = nx_platform_stop();
    nx_result_t result = first;
    while (result != NX_SUCCESS) {
        result = nx_platform_stop();
    }
    return first;
}

/** \brief The application explicitly owns startup and its sole executor. */
int main(void) {
    nx_platform_diagnostic_t diagnostic = {0};
    const nx_platform_start_result_t start =
        nx_platform_start_diagnosed(&diagnostic);
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS) {
        /* A rejected restart may report an existing owner's effects. Only
         * our own rollback failure or retained System requires withdrawal. */
        if (start.cleanup != NX_SUCCESS ||
            (diagnostic.phase == NX_PLATFORM_PHASE_SYSTEM &&
             start.remaining_effects != 0U)) {
            (void)withdraw();
        }
        return 1;
    }
#if defined(NEXUS_BACKEND_FREERTOS)
    /* This FreeRTOS port only returns on rejection before bootstrap. */
    const nx_result_t entered = nx_os_run(bootstrap, NULL);
    if (entered == NX_ERROR_INVALID || entered == NX_ERROR_CONTEXT) {
        (void)withdraw();
    }
    return 2;
#else
    feedback(NULL);
    if (withdraw() != NX_SUCCESS) {
        return 4;
    }
    return operation == NX_SUCCESS && drive_stop == NX_SUCCESS &&
                   wheel_stop == NX_SUCCESS
               ? 0
               : 3;
#endif
}
