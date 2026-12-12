/**
 * \file layout.h
 * \brief Two exclusive TIMER0 GPIO and channel layouts compiled by assembly.
 * \author Nexus Team
 */
#ifndef NX_GD32_TIMER0_LAYOUT_H
#define NX_GD32_TIMER0_LAYOUT_H
#define PAIR_PWM (TIMER_OC_MODE_PWM0 | TIMER_CHCTL0_CH0COMSEN)
#if defined(NX_GD32_TIMER0_GROUP)
#include "drivers/pwm_group/group.h"
#define PAIR_GPIO   GPIOE
#define GPIO_GATE   RCU_AHB1EN_PEEN
#define GPIO_RESET  RCU_AHB1RST_PERST
#define BREAK_INDEX 15U
#define MAINS       (GPIO_PIN_9 | GPIO_PIN_11 | GPIO_PIN_13)
#define COMPLEMENTS (GPIO_PIN_8 | GPIO_PIN_10 | GPIO_PIN_12)
#define OUTPUT_MODES                                                           \
    (GPIO_CTL_CTL8 | GPIO_CTL_CTL9 | GPIO_CTL_CTL10 | GPIO_CTL_CTL11 |         \
     GPIO_CTL_CTL12 | GPIO_CTL_CTL13)
#define AF0 UINT32_C(0)
#define AF1                                                                    \
    (GPIO_AFSEL1_SEL8 | GPIO_AFSEL1_SEL9 | GPIO_AFSEL1_SEL10 |                 \
     GPIO_AFSEL1_SEL11 | GPIO_AFSEL1_SEL12 | GPIO_AFSEL1_SEL13 |               \
     GPIO_AFSEL1_SEL15)
#define MAINS_IDLE (TIMER_CTL1_ISO0 | TIMER_CTL1_ISO1 | TIMER_CTL1_ISO2)
#define COMPLEMENTS_IDLE                                                       \
    (TIMER_CTL1_ISO0N | TIMER_CTL1_ISO1N | TIMER_CTL1_ISO2N)
#define MASTER_TRIGGER TIMER_TRI_OUT_SRC_O3CPRE
#define PAIR_CHANNELS                                                          \
    (TIMER_CHCTL2_CH0EN | TIMER_CHCTL2_CH0NEN | TIMER_CHCTL2_CH1EN |           \
     TIMER_CHCTL2_CH1NEN | TIMER_CHCTL2_CH2EN | TIMER_CHCTL2_CH2NEN)
#define CHANNEL_MODE0 (PAIR_PWM | (PAIR_PWM << 8U))
#define CHANNEL_MODE1                                                          \
    (PAIR_PWM | ((TIMER_OC_MODE_PWM1 | TIMER_CHCTL0_CH0COMSEN) << 8U))
#else
#define PAIR_GPIO        GPIOA
#define GPIO_GATE        RCU_AHB1EN_PAEN
#define GPIO_RESET       RCU_AHB1RST_PARST
#define BREAK_INDEX      6U
#define MAINS            GPIO_PIN_8
#define COMPLEMENTS      GPIO_PIN_7
#define OUTPUT_MODES     (GPIO_CTL_CTL7 | GPIO_CTL_CTL8)
#define AF0              (GPIO_AFSEL0_SEL6 | GPIO_AFSEL0_SEL7)
#define AF1              GPIO_AFSEL1_SEL8
#define MAINS_IDLE       TIMER_CTL1_ISO0
#define COMPLEMENTS_IDLE TIMER_CTL1_ISO0N
#define MASTER_TRIGGER   0U
#define PAIR_CHANNELS    (TIMER_CHCTL2_CH0EN | TIMER_CHCTL2_CH0NEN)
#define CHANNEL_MODE0    PAIR_PWM
#define CHANNEL_MODE1    0U
#endif
#define BREAK_PIN (UINT32_C(1) << BREAK_INDEX)
#define OUTPUTS   (MAINS | COMPLEMENTS)
#define PADS      (BREAK_PIN | OUTPUTS)
#define MODES     (OUTPUT_MODES | (UINT32_C(3) << (2U * BREAK_INDEX)))
#define AF1_BITS  UINT32_C(0x11111111)
#endif
