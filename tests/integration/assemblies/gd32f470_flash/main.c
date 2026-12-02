/**
 * \file            main.c
 * \brief           Verify the selected F470 FMC facade without issuing a pulse
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/flash.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_flash_port_t* flash = nx_factory_flash_ref(NX_FLASH_REF_PHYSICAL);
    const nx_flash_geometry_t* geometry = nx_flash_port_geometry(flash);
    if (geometry == NULL || geometry->size != 1024U * 1024U) {
        return 2;
    }
    uint32_t data = 0;
    const nx_result_t read = nx_flash_port_read(flash, 0U, &data, sizeof data);
    const nx_result_t program =
        nx_flash_port_program(flash, 0U, &data, sizeof data, 0);
    const nx_result_t erase = nx_flash_port_erase(flash, 0U, 4096U, 0);
    const nx_result_t recovered = nx_flash_port_recover(flash);
    const nx_result_t stop = nx_platform_stop();
    return read == NX_SUCCESS && program == NX_ERROR_PERMISSION &&
                   erase == NX_ERROR_PERMISSION && recovered == NX_SUCCESS &&
                   stop == NX_SUCCESS
               ? 0
               : 3;
}
