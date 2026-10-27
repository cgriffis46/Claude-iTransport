# rain: the tipping-bucket rain gauge

The firmware side of Claude-WX's `rain_gauge`: an 8" knife-edge gauge,
**0.01" a tip** (8.24 mL), a reed switch closed once a tip by a magnet in
the bucket's keel.

The plan: an **STM32L432KC node on FreeRTOS** with its own external RTC
(DS3231), SPI NOR + LittleFS for the log, and an SX1262 sending reports over
**MeshCore** to a gateway (an ESP32 on the receiver panel's Nano socket) that
uploads to Weather Underground. This folder holds the parts that don't
depend on the board. Each one is tested on the PC.

```
reed switch ──EXTI──► xRainLogger::edgeFromISR()
                        TipCounter: 100 ms lockout, total, bounces, intervals
                        4-byte tick stamp ──► stream buffer
logger task ──► step(): LogBatcher (32 tips or 60 s) ──► TimeBase (tick → UTC)
                        ──► RainLogWriter ──► rain/2026-10.bin  (iRainStore)
                        ──► saveTotal() ──► rain/total
report task ──► ReportScheduler (now / 60 s raining / 15 min dry)
                        Report {total, rate, peak, ...} ──► MeshCore 0xFF52
gateway ──► decodeReport() ──► RainAccumulator ──► rainin, dailyrainin
        ──► encodeTimeSync() ──► MeshCore 0xFF54 ──► node: timeSyncSteps()
```

| File | What it is |
| --- | --- |
| `inc/RainTipCounter.h` | Debounce (100 ms lockout from the last tip), the tip total, bounces, last and shortest interval. Written in the interrupt, read anywhere (32-bit atomics). |
| `inc/RainRate.h` | Rate in 0.01 in/hr from the tip interval. It falls away once the time since the last tip is longer than the interval, and is 0 after 15 minutes without a tip (as Davis consoles do it; general knowledge). |
| `inc/RainTimeBase.h` | UTC from the free-running ms tick, set from the RTC and time syncs. Reads are guarded by a sequence count. |
| `inc/iRainStore.h` | The file system as the log sees it: one open file, plus small files written whole. |
| `inc/RainLog.h`, `src/RainLog.cpp` | The monthly log: a 16-byte header, then 4-byte records of ms since the month's start. A writer (splits by month, clamps a clock set back, never writes into a file that isn't its own), a reader (binary search by time), and the saved total. |
| `inc/RainLogBatcher.h` | When to write: 32 tips or the oldest 60 s old, holding off 5 s after a failure. |
| `inc/RainMessages.h`, `src/RainMessages.cpp` | The 20-byte report and the 10-byte time sync, as MeshCore group data. |
| `inc/RainReportScheduler.h` | When the node reports. |
| `inc/RainAccumulator.h`, `src/RainAccumulator.cpp` | The gateway: the last hour (in minute bins) and today since local midnight, from tip totals. Handles lost reports, long silences, resets and daylight saving. |
| `hw/freertos/inc/xRainLogger.h` | The interrupt and the logger task (native FreeRTOS stream buffer, trigger level 32 stamps). |
| `storage/` | `LittleFsRainStore`: the store on iNetTransport's `LittleFsNor`. |

## Sizes

- A 12" day is 1200 tips, 4.8 KB. A 50" year is about 20 KB.
- Compiled for Cortex-M4F at -Os against FreeRTOS V10.5.1's headers:
  - `RainLog` 2.0 KB, `RainAccumulator` 0.6 KB, `RainMessages` 0.2 KB, `LittleFsRainStore` 0.9 KB.
  - An application with `xRainLogger<64>`, the scheduler and the rate: 1.4 KB code and 1.4 KB RAM (stamp buffers 256 B, UTC buffer 512 B, batch 256 B; plus the stream buffer's 256 B heap allocation).

## Tests

```
cmake -S iWeather -B build -DSENSOR_FW_BUILD_TESTS=ON [-DLITTLEFS_DIR=<littlefs v2.9.3>]
cmake --build build && ctest --test-dir build
```

| Test | Checks | What it covers |
| --- | --- | --- |
| `rain_core_test` | 102 | Debounce, rate, time base, scheduler, batcher, message bytes |
| `rain_log_test` | 103 | Months, header bytes, a 12" day, month edges, clamping, store faults, foreign files |
| `rain_log_lfs_test` | 178 | The same on LittleFS on a simulated W25Q16, plus a power cut at every flash operation of an append (either none of the batch or all of it, never broken) |
| `rain_accumulator_test` | 46 | Steady rain, local midnight, daylight saving, a third of the reports lost, a 2-hour silence, a silence across midnight, resets, the gateway's clock going back |
| `xrain_logger_test` | 39 | The interrupt and task on a FreeRTOS stand-in (its stream buffer following V10.5.1's `stream_buffer.c`): an hour of 2"/hr rain with bounces, a tip's time to the log, a 10 tips/s burst, no time at start, a failing store, a stalled task |

17 deliberate breaks were caught. Each test file's header has a one-line `g++` command.

## Not done or not verified

- Nothing here has run on a board. There is no node application yet: wiring the DS3231 to `TimeBase`, the SX1262 and `meshcore::Node`, the report task, and the gateway's WU upload are still to write.
- The rain-rate rule (decay, 15 minutes to zero) is general knowledge of Davis consoles, not taken from a Davis document.
- Weather Underground's upload fields: `rainin` is "rain over the past hour" and `dailyrainin` is "rain since the start of the day", both in inches. That's how openHAB's `wundergroundupdatereceiver` binding (citing WU's [PWS Upload Protocol](https://support.weather.com/s/article/PWS-Upload-Protocol?language=en_US) page) and pywws describe them; the WU page itself couldn't be reached from here. The same sources give the upload: a GET to `https://rtupdate.wunderground.com/weatherstation/updateweatherstation.php` with `ID`, `PASSWORD` (the device's key), `action=updateraw`, `dateutc` (`YYYY-MM-DD HH:MM:SS` or `now`) and `softwaretype`, answered `success`.
- The report and time sync use MeshCore's development data types (FF00-FFFF), which MeshCore doesn't allocate. Group packets are authenticated only by the channel key, so use a private channel.
- The time sync reaches the node late by up to the mesh's listen-before-talk wait (4 s), so the node steps its clock only when it is more than 2 s off.
- If a sync fails after the data reached the flash, the retry can write a batch twice: a duplicate, never a gap.
