/** \file wake.h
 *  \brief Cold lifecycle for selected GD32F470 RMII MAC wake detection.
 *  \author Nexus Team
 */
#ifndef NX_GD32_ETH_WAKE_PRIVATE_H
#define NX_GD32_ETH_WAKE_PRIVATE_H
#include "eth_mac.h"
void nx_gd32_eth_magic_bind(nx_eth_mac_t* mac);
nx_result_t nx_gd32_eth_magic_unbind(nx_eth_mac_t* mac, nx_time_us_t deadline);
#endif
