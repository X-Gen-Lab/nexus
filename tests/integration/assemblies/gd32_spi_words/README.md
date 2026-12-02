# GD32 SPI0 and SPI1 polling master

The reference assemblies select SPI0 on PA5/SCK, PA6/MISO and PA7/MOSI with PA4 as software chip select. SPI1 uses PB13/SCK, PB14/MISO and PB15/MOSI with PB12 as software chip select. Both use the IRC clock profile. SPI0 receives on the 8-bit endpoint in mode 0. SPI1 exchanges native 16-bit words in mode 3, least-significant bit first. GPIO chip selects stay low through all segments of one call. The 16-bit elements are numeric values in native storage.

GD32F403xx Datasheet Rev 3.5 Tables 2-5 through 2-9 and GD32F403 User Manual Rev 3.3 Table 8-9 and chapter 19 describe the AFIO mapping and FF16 frame size. GD32F470xx Datasheet Rev 2.3 pin definitions and Table 2-13 identify AF5. GD32F4xx User Manual Rev 3.5 chapter 21 specifies the frame format and TBE/TRANS transmit-tail procedure. Physical qualification requires a wired peer and captures of SCK, CS, MOSI and MISO at the requested rate.
