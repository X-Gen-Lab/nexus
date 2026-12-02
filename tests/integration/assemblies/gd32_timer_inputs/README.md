# GD32 capture and quadrature inputs

TIMER3 captures edges on PB6 AF2 into a caller-owned ring. Its 16-bit counter runs at one microsecond per tick in this assembly. Each event includes the raw modulo count and a separate software time at interrupt service. A later edge can overwrite an unread capture register. The driver counts observable loss incidents and preserves unread ring entries across stop.

TIMER4 decodes PA0/PA1 AF2 as quadrature channels A/B. The example selects x4 counting. The 32-bit modulo position remains available while stopped. The API returns elapsed observations without inferring mechanical position or direction across missed wraps. The independent watchdog frequency probe also needs TIMER4 and cannot coexist with this selection.

All 79 exact ordering codes have these three bonded pads. Verification uses the IRC16 software profile. An external signal source, electrical compatibility and a maximum edge rate still require board measurements.
