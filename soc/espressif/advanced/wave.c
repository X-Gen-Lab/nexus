/**
 * \file            wave.c
 * \brief           Edge-aligned MCPWM and single-pulse RMT transmission
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/rmt_tx.h"
#include "esp_attr.h"
#include "lifecycle.h"

static esp_slot_t rmt;
static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;
static rmt_symbol_word_t pulse;
static bool enabled;
static bool pending;
static bool quarantined;

nx_result_t nx_esp_rmt_open(nx_esp_rmt_t* owner, int pin, bool dma) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || !nx_esp_pin_valid(pin, true))
        return NX_ERROR_INVALID;
#if !SOC_RMT_SUPPORT_DMA
    if (dma)
        return NX_ERROR_UNSUPPORTED;
#endif
    if (claim(&rmt, owner, nx_esp_pin_bit(pin), &owner->retained) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    rmt_tx_channel_config_t cfg = {
        .gpio_num = pin,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,
        .mem_block_symbols = dma ? 256 : SOC_RMT_MEM_WORDS_PER_CHANNEL,
        .trans_queue_depth = 1,
        .flags.with_dma = dma};
    static const rmt_copy_encoder_config_t copy;
    NX_ESP_TRY(owner, rmt_new_tx_channel(&cfg, &channel));
    NX_ESP_TRY(owner, rmt_new_copy_encoder(&copy, &encoder));
    NX_ESP_TRY(owner, rmt_enable(channel));
    enabled = true;
    rmt.ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_rmt_send(nx_esp_rmt_t* owner, uint16_t high_us,
                            uint16_t low_us) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&rmt, owner))
        return NX_ERROR_STATE;
    if (pending)
        return NX_ERROR_BUSY;
    if (!high_us || !low_us || high_us > 32767U || low_us > 32767U)
        return NX_ERROR_INVALID;
    pulse.val =
        (uint32_t)high_us | UINT32_C(0x8000) | ((uint32_t)low_us << 16U);
    rmt_transmit_config_t tx = {.flags.queue_nonblocking = 1};
    NX_ESP_TRY(owner,
               rmt_transmit(channel, encoder, &pulse, sizeof(pulse), &tx));
    pending = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_rmt_drain(nx_esp_rmt_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || rmt.key != owner)
        return NX_ERROR_STATE;
    if (pending) {
        NX_ESP_TRY(owner, rmt_tx_wait_all_done(channel, 0));
        pending = false;
    }
    return NX_SUCCESS;
}

nx_result_t nx_esp_rmt_close(nx_esp_rmt_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(rmt, owner);
    if (quarantined)
        return NX_ERROR_STATE;
    nx_result_t result = nx_esp_rmt_drain(owner);
    if (result != NX_SUCCESS)
        return result;
    if (enabled) {
        NX_ESP_TRY(owner, rmt_disable(channel));
        enabled = false;
    }
    if (encoder) {
        NX_ESP_TRY(owner, rmt_del_encoder(encoder));
        encoder = NULL;
    }
    if (channel) {
        /* IDF 6 can free the interrupt and DMA channel before a later
         * link-list delete fails. A partially destroyed handle is terminal. */
        esp_err_t error = rmt_del_channel(channel);
        if (error != ESP_OK) {
            quarantined = true;
            return sdk_result(&owner->raw, error);
        }
        channel = NULL;
    }
    return release(&rmt, &owner->retained, &owner->raw);
}

#if SOC_MCPWM_SUPPORTED
#include "driver/mcpwm_prelude.h"
static esp_slot_t pwm;
static mcpwm_timer_handle_t timer;
static mcpwm_oper_handle_t op;
static mcpwm_cmpr_handle_t compare;
static mcpwm_gen_handle_t output;
static bool timer_enabled;
static bool running;
static bool stopping;
static uint32_t stopped;
static uint16_t period;

static bool IRAM_ATTR on_stop(mcpwm_timer_handle_t handle,
                              const mcpwm_timer_event_data_t* event,
                              void* user) {
    (void)handle;
    (void)event;
    (void)user;
    __atomic_store_n(&stopped, 1U, __ATOMIC_RELEASE);
    return false;
}

nx_result_t nx_esp_mcpwm_open(nx_esp_mcpwm_t* owner, int pin,
                              uint16_t period_us, uint16_t high_us) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || !nx_esp_pin_valid(pin, true) || !high_us ||
        high_us >= period_us)
        return NX_ERROR_INVALID;
    if (claim(&pwm, owner, nx_esp_pin_bit(pin), &owner->retained) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    period = period_us;
    mcpwm_timer_config_t cfg = {.clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
                                .resolution_hz = 1000000,
                                .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
                                .period_ticks = period_us};
    mcpwm_operator_config_t oper = {.group_id = 0};
    mcpwm_comparator_config_t cmp = {.flags.update_cmp_on_tez = true};
    mcpwm_generator_config_t gen = {.gen_gpio_num = pin};
    mcpwm_timer_event_callbacks_t callbacks = {.on_stop = on_stop};
    NX_ESP_TRY(owner, mcpwm_new_timer(&cfg, &timer));
    NX_ESP_TRY(owner,
               mcpwm_timer_register_event_callbacks(timer, &callbacks, NULL));
    NX_ESP_TRY(owner, mcpwm_new_operator(&oper, &op));
    NX_ESP_TRY(owner, mcpwm_operator_connect_timer(op, timer));
    NX_ESP_TRY(owner, mcpwm_new_comparator(op, &cmp, &compare));
    NX_ESP_TRY(owner, mcpwm_comparator_set_compare_value(compare, high_us));
    NX_ESP_TRY(owner, mcpwm_new_generator(op, &gen, &output));
    NX_ESP_TRY(owner, mcpwm_generator_set_action_on_timer_event(
                          output,
                          MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                                       MCPWM_TIMER_EVENT_EMPTY,
                                                       MCPWM_GEN_ACTION_HIGH)));
    NX_ESP_TRY(owner, mcpwm_generator_set_action_on_compare_event(
                          output, MCPWM_GEN_COMPARE_EVENT_ACTION(
                                      MCPWM_TIMER_DIRECTION_UP, compare,
                                      MCPWM_GEN_ACTION_LOW)));
    NX_ESP_TRY(owner, mcpwm_timer_enable(timer));
    timer_enabled = true;
    NX_ESP_TRY(owner, mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));
    running = true;
    pwm.ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_mcpwm_set(nx_esp_mcpwm_t* owner, uint16_t high_us) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&pwm, owner))
        return NX_ERROR_STATE;
    if (!high_us || high_us >= period)
        return NX_ERROR_INVALID;
    return sdk_result(&owner->raw,
                      mcpwm_comparator_set_compare_value(compare, high_us));
}

nx_result_t nx_esp_mcpwm_close(nx_esp_mcpwm_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(pwm, owner);
    if (running && !stopping) {
        NX_ESP_TRY(owner, mcpwm_generator_set_force_level(output, 0, true));
        __atomic_store_n(&stopped, 0U, __ATOMIC_RELEASE);
        NX_ESP_TRY(owner,
                   mcpwm_timer_start_stop(timer, MCPWM_TIMER_STOP_EMPTY));
        stopping = true;
    }
    if (stopping) {
        if (!__atomic_load_n(&stopped, __ATOMIC_ACQUIRE))
            return NX_ERROR_BUSY;
        running = false;
        stopping = false;
    }
    if (timer_enabled) {
        NX_ESP_TRY(owner, mcpwm_timer_disable(timer));
        timer_enabled = false;
    }
    if (output) {
        NX_ESP_TRY(owner, mcpwm_del_generator(output));
        output = NULL;
    }
    if (compare) {
        NX_ESP_TRY(owner, mcpwm_del_comparator(compare));
        compare = NULL;
    }
    if (op) {
        NX_ESP_TRY(owner, mcpwm_del_operator(op));
        op = NULL;
    }
    if (timer) {
        NX_ESP_TRY(owner, mcpwm_del_timer(timer));
        timer = NULL;
    }
    return release(&pwm, &owner->retained, &owner->raw);
}
#else
nx_result_t nx_esp_mcpwm_open(nx_esp_mcpwm_t* owner, int pin,
                              uint16_t period_us, uint16_t high_us) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    (void)owner;
    (void)pin;
    (void)period_us;
    (void)high_us;
    return NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_esp_mcpwm_set(nx_esp_mcpwm_t* owner, uint16_t high_us) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    (void)owner;
    (void)high_us;
    return NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_esp_mcpwm_close(nx_esp_mcpwm_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    return owner ? NX_SUCCESS : NX_ERROR_INVALID;
}
#endif
