/* The vendor Reset_Handler clears [_sbss, _ebss) on both GD32 packages. */
SECTIONS
{
    .nx_fault_noinit (NOLOAD) :
    {
        . = ALIGN(4);
        KEEP(*(.bss.nx_matrix_fault))
    } :ram
}
INSERT BEFORE .bss;
ASSERT(__nx_msp_end - __nx_msp_start == 2048, "GD32 fault reference requires a 2 KiB MSP")
