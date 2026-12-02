# GD32F407ZGT6 current-reference software reference

PB0 on LQFP144 pin 46 carries IREF. Both example assemblies keep the output
disabled through startup. The public API accepts signed nominal microamperes.
Positive values source current and negative values sink current. Zero disables
the output. The low-power range accepts every integer from −63 to +63 µA. The
high-current range accepts multiples of 8 µA from −504 to +504 µA. A read
returns the digital setpoint at the reset trim, along with the selected range.

The fixture identifies a chip package. PCB connectivity, load compliance,
source and sink accuracy, settling time and temperature drift require physical
measurements. No physical current has been measured. PA/PB alternate-function
users must release PB0 before selecting this route.

GD32F4xx User Manual Rev3.5 chapter 13, pp274–275, specifies the analog pad
mode, enable, step, polarity and trim. Each supported ordering uses its own
datasheet PB0 row as listed under the `iref` anchor in the package references.

Link `Nexus::GD32IrefTrim` with a selected GD32 IREF assembly to access the
five-bit CPT code through `nexus/soc/gd32_iref_trim.h`. Both operations require
a prepared, disabled output. Use the signed-microamp port to set zero before
trimming. Stop restores the admitted reset code 15. The optional example accepts
`-DNEXUS_EXAMPLE_IREF_TRIM_CODE=<0..31>` and verifies the supplied code without
enabling the output. Select a calibration value through external measurement.
The default example and the generic port use no additional state.
