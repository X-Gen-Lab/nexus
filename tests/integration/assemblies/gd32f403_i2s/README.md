# GD32F403ZET6 continuous I²S transmit

This bare-metal firmware streams signed little-endian stereo samples from three 64-byte blocks over I2S1. It refills a private circular DMA buffer and stops after two completed blocks. WS, CK and SD are PB12, PB13 and PB15 (LQFP144 pins 73, 74 and 76). The frame uses Philips I²S, two 16-bit slots, low idle CK, and no MCLK.

The 8 MHz IRC8M divided by 512 gives 15,625 frames/s nominally for the requested 16,000. Firmware assumes the datasheet’s 3.3 V IRC8M envelope of 7.832–8.168 MHz. The project sets a conservative 17,000 frames/s maximum and requires a service observation within 300 µs. DMA0 channel 4 IRQ observes half and full boundaries. The producer supplies a replacement whole block before the next boundary. A missing block, late observation or ambiguous lap terminates the session.

The software fixture targets the MCU pins. GD32403Z-EVAL User Guide V2.0 Figure 4-8 also shows a PCM1770 that uses PC6/MCK and separate control pins. This fixture provides no codec initialization. Pin waveforms, analog audio and board timing await physical measurement.
