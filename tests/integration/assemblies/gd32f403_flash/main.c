/**
 * \file            main.c
 * \brief           External F403 Flash geometry and read consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/flash.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_flash_port_t* port = nx_factory_flash_ref(NX_FLASH_REF_PHYSICAL);
    const nx_flash_geometry_t* geometry = nx_flash_port_geometry(port);
    uint8_t first = 0U;
    const nx_result_t read_result =
        geometry == NULL ? NX_ERROR_STATE
                         : nx_flash_port_read(port, 0U, &first, sizeof first);
    return nx_platform_stop() == NX_SUCCESS && read_result == NX_SUCCESS ? 0
                                                                         : 2;
}
