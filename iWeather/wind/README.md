# iWeather/wind: the wind vane and averaged wind

For Claude-WX's wind vane (`wind_vane/` there: the printed parts). The vane
carries an RS485 board, an AS5600 magnetic angle sensor and an STM32G031
answering Modbus RTU; the station's controller reads it through
itransport's `ModbusRtuMaster` on an RS485 UART.

```
               iTransport (RS485 UART: Stm32HalUartTransport, EspIdfUartTransport, ...)
                    |
            modbus::ModbusRtuMaster   (itransport; one per bus, shared)
                    |
   wind::iWindVane  +-- WindVaneBase (calibration: north offset, reversed)
                    |      +-- Rs485WindVane   the AS5600 board (WindVaneRegisters.h)
                    |      +-- AdcWindVane     a linear analog vane on an iAnalogInput
                    +-- VectorMeanWindVane<N>  any vane + any iAnemometer:
                                               the speed-weighted vector mean
```

Application code takes a `wind::iWindVane&` and can't tell a raw vane from a
10 minute mean.

```cpp
static Stm32HalUartTransport          rs485(&huart1);   // CubeMX: RS485 hardware flow control
static modbus::ModbusRtuMaster        bus(rs485);
static wind::Rs485WindVane            vane(bus);
static wind::VectorMeanWindVane<120>  twoMin(vane, anemometer);   // 120 x 1 s
static wind::VectorMeanWindVane<600>  tenMin(vane, anemometer);   // 600 x 1 s

void poll(uint32_t now) {            // a thread's loop, every few ms
    bus.main(now);                   // the master first: it delivers answers
    vane.main(now);
    anemometer.main(now);
    twoMin.main(now);
    tenMin.main(now);
}

float deg = tenMin.directionDeg();   // NAN unless Ok (Calm, too few samples...)
wind::Reading r = tenMin.direction(); // or the value with its status and time
```

Set the mounting calibration once: `vane.setCalibration({northOffsetDeg, reversed})`.
The board reports the mechanical magnet angle, so a board swap needs no
re-flash. Claude-WX's vane hangs upside down with the AS5600 facing down at
the magnet: expect `reversed = true` (or tie the AS5600's DIR pin high);
check it on the bench.

## Statistics

`VectorMeanWindVane::statistics()` gives, over the window: the vector-mean
direction (speed weighted), resultant speed, unit-vector mean direction,
scalar mean speed, steadiness (resultant / scalar), Yamartino sigma-theta,
and the u/v components. `InsufficientData` until 75 % of the window holds
valid pairs; `Calm` when the scalar mean is under 0.5 m/s.

Sums are exact integers (cm/s and Q15), so there is no drift however long
it runs. 12 bytes a slot: 7.2 KB for 10 minutes at 1 Hz.

## Status

| Status | Means |
| --- | --- |
| `NotReady` | no reading yet |
| `SensorFault` | the board sees no magnet, or can't reach its AS5600 |
| `Stale` | the board answers, its sample counter stopped (8 polls); an analog sample too old |
| `Timeout` / `CommError` | 3 failed polls in a row (fewer just let the reading age) |
| `OutOfRange` | an analog vane outside its band (open or short) |
| `Calm`, `InsufficientData` | the vector mean only |

After a fault, `direction().value` keeps the last good direction.

## Not done yet

The vane board's firmware (the Modbus slave, sharing `WindVaneRegisters.h`)
and PCB, an anemometer driver, an `x*` thread for the master and its devices,
setting the board's address and baud rate from the host. Not run on hardware.

`wind_test` (host): the averager, the decorator, the RS485 vane on the real
`ModbusRtuMaster` over a simulated board, the analog vane.
