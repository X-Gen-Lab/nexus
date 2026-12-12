# GD32F470ZGT6 Liangshan FPC2 RGB scanout

The public consumer selects the C7380512 RGB565 module and W9825G6KH-6I U2
SDRAM from the Liangshan board package. Its active-high PD13 backlight starts low and returns low on exit. It fills two 800 × 480 checkerboards
with an exclusive CPU window loan, returns that loan, submits the first frame,
replaces it, cancels the second and re-acquires the CPU window after settlement.
The first 1,536,000 bytes of U2 are application scratch space. The firmware
keeps descriptors in internal SRAM across failed withdrawal.

The scanout owner records fresh reload completion and vertical blank, then
confirms that the previous frame is disabled and its address cleared. It parks
SDRAM in self-refresh, checks two timer ticks in that state, resumes normal
operation and checks the exit interval before settling the old frame.
Failure retains the display and memory receipts. A replacement includes a
blank interval. Panel timing, image quality and sustained bus bandwidth
require measurements on the fitted board.

[Board wiring and timing sources](../../../../boards/gd32f470_liangshan/README.md)
