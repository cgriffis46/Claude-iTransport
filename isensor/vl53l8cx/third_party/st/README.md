# ST's VL53L8CX buffers

`vl53l8cx_buffers.h` is ST's, unchanged: the sensor's firmware (86016
bytes, "MM1.8"), its default configuration (972 bytes), the default
crosstalk (776 bytes) and the NVM read command (40 bytes), from ST's
VL53L8CX ultra lite driver (ULD) 1.3.0 as stm32duino carries it
(github.com/stm32duino/VL53L8CX, library 2.1.0, commit a93a9d6).
Copyright (c) 2021 STMicroelectronics; the stm32duino library's licence,
BSD-3-Clause, is `LICENSE` here.

`../../src/vl53l8cx_buffers.c` compiles it once, as C (so the arrays have
external linkage), with `vl53l8cx_platform.h` here (ours, not ST's)
standing in for ST's platform header: one target per zone, so the one byte of the default
configuration that depends on it (offset 107, `VL53L8CX_FW_NBTAR_RANGING`)
is 2. The driver sends that byte for its own target count.
