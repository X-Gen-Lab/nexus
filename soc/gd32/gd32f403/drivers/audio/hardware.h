/**
 * \file hardware.h
 * \brief GD32F403 I2S1 and DMA0 channel four ownership
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_AUDIO_HW_H
#define NX_GD403_AUDIO_HW_H
#include "gd32f403_dma.h"
#include "gd32f403_gpio.h"
#include "gd32f403_spi.h"
#include "nexus/arch/arch.h"
#include "tx.h"
#define NX_AUDIO_HT  DMA_INTF_HTFIF
#define NX_AUDIO_TC  DMA_INTF_FTFIF
#define NX_AUDIO_ERR DMA_INTF_ERRIF
bool nx_gd403_audio_task(void);
bool nx_gd403_audio_span(const nx_gd403_audio_t*, const void*, size_t, size_t);
bool nx_gd403_audio_route(const nx_gd403_audio_t*);
bool nx_gd403_audio_idle(const nx_gd403_audio_t*);
bool nx_gd403_audio_arm(nx_gd403_audio_t*);
bool nx_gd403_audio_running(const nx_gd403_audio_t*);
uint32_t nx_gd403_audio_events(void);
void nx_gd403_audio_ack(uint32_t);
void nx_gd403_audio_withdraw(void);
bool nx_gd403_audio_retire(nx_gd403_audio_t*);
nx_result_t nx_gd403_audio_release(nx_gd403_audio_t*);
#endif
