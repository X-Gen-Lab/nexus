/** \file gd32f470_eth_wake.h
 *  \brief Terminal MAC Magic Packet event on the selected RMII software board.
 *  \author Nexus Team
 */
#ifndef NEXUS_GD32F470_ETH_WAKE_H
#define NEXUS_GD32F470_ETH_WAKE_H
#include "nexus/io/ethernet.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Quiesce the linked raw port and enable the station's Magic Packet
 * detector. \note Privileged unmasked Thread only. A pending loan prevents
 * admission. A successful arm consumes the raw session. Keep the PHY and its
 *        external 50 MHz reference running through event withdrawal.
 */
nx_result_t nx_gd32_eth_magic_arm(const nx_eth_port_t* port,
                                  nx_time_us_t deadline);
/** \brief Await the hardware MPKR flag and acknowledge its RX clock domain.
 *  \note A finite core-time deadline covers waiting and read-clear. This
 *        operation keeps the CPU running. EXTI19 is routed as an event.
 */
nx_result_t nx_gd32_eth_magic_wait(const nx_eth_port_t* port,
                                   nx_time_us_t deadline);
/** \brief Withdraw detection, then stop and restart the platform to resume raw
 * traffic. \note Failure retains the detector and event-line cleanup for retry.
 */
nx_result_t nx_gd32_eth_magic_cancel(const nx_eth_port_t* port,
                                     nx_time_us_t deadline);
#ifdef __cplusplus
}
#endif
#endif
