# iDisplay

Displays, and a small GUI that runs on them: screens, menus, fields for
editing settings with three buttons, and a CMSIS-RTOS2 task that owns
the display.

```
inc/, src/      display_core
                  iTextSurface    a grid of character cells with a cursor; what screens draw on
                  MonoCanvas      a 1 bit frame buffer (SSD1306 page layout) that is also an iTextSurface
                  Font5x7         ASCII 0x20-0x7E and a degree sign at 0x7F, in 6x8 cells
                  iDisplayDevice  what a display driver provides: text(), requestFlush(), main(), idle(), failed()
ssd1306/        SSD1306 128x64 / 128x32 OLED, over I2C (ssd1306) or 4-wire SPI (ssd1306_spi);
                xssd1306 sleeps with osDelay() while a transfer is in flight
hd44780/        HD44780 character LCD (16x1 up to 40x2 and 20x4) behind an I2C expander:
                the PCF8574 board or Adafruit's MCP23008 backpack; xhd44780 for CMSIS-RTOS2
gui/            idisplay_gui, no RTOS
                  xScreen, xNavigator  a screen and how it changes the screen shown
                  xGuiCore             the screen stack and what each event does to it
                  xMenu, xMenuScreen   scrolling menu; items open a screen, run an action, or go back
                  xYesNoField, xChoiceField, xTextField   the fields an edit screen is made of
                  xTimeHHMM, xTimeHHMMSS   a time of day at a fixed place ("HH:MM", "HH:MM:SS")
                  xButton              edge debouncing (safe in an interrupt), long press, auto-repeat
hw/freertos/    xGui (the GUI task), xGuiButton, xGuiButtonGroup (the timer for
                long presses and auto-repeat), and xGuiTicker (a timer that posts
                refreshes), CMSIS-RTOS2
hmi/            idisplay_hmi: an HMI described in JSON
                  tools/hmi_gen.py     JSON -> const tables (C++) and a browser preview page
                  xHmi                 the HMI as one xScreen: draws the tables, keys move between screens
                  iTagSource           where its values come from (PLCTransport: PlcTagSource)
                  examples/plant.json  three screens on a 20x4 LCD
```

## How it fits together

```
 pin interrupt ──► xGuiButton ──┐
 button timer ───► (Held,Repeat)┤
                                ├──► queue (1 slot) ──► xGui task ──► xGuiCore ──► top xScreen
 other threads ──► xGui::post ──┘                         │              (onKey / onRefresh /
   (Refresh, Show, Push, Pop, Home)                        │               show, push, pop, home)
                                                           ▼
                                        render() into the frame buffer, requestFlush(),
                                        display.main() until idle: only changed pages go out
```

- The buttons only post key events to the queue. They never call a
  screen or touch the display.
- The GUI task only acts on what it takes off the queue. It has no timer
  and doesn't poll. To show new readings, post `xGuiEvent::refresh()`
  from the thread that has them.
- The queue holds one event, which provides the flow control. While an
  event is waiting, or the last one is still being drawn, a new press
  finds the queue full and is dropped. `xButton` also debounces each
  edge in time, so contact bounce doesn't reach the queue.
- **Long presses and auto-repeat.** A button can be *plain* (`Pressed` as it goes down),
  *long press* (`Pressed` when let go before the long-press time, or `Held` once it reaches
  it, never both), or *auto-repeat* (`Pressed`, then `Repeat` while held). Holding needs a
  clock and a pin interrupt cannot start a CMSIS-RTOS2 timer, so `xGuiButtonGroup` runs a
  periodic timer (20 ms) that asks each button and posts `Held`/`Repeat` to the same queue.
  A `Repeat` that finds the queue full is dropped, so repeating never runs ahead of drawing.
- The ready-made widgets use them: Up/Down step on `Pressed` and `Repeat`; Enter chooses on
  `Pressed`; holding Enter (`Held`) is back in a menu and cancel in a field. With three
  buttons: Up/Down auto-repeat, Enter long press.
- Screens run in the GUI task. They change screens through the
  `xNavigator` they are handed, which takes effect straight away.
- Drawing goes into RAM only. The driver sends a page only when it has
  changed since it was last sent: it keeps a hash of each page it has
  sent. A screen that is cleared and redrawn the same costs no bus time.

## Example (STM32, CMSIS-RTOS2)

```cpp
#include "Stm32HalI2CTransport.h"
#include "xssd1306.h"
#include "xGui.h"
#include "xMenu.h"
#include "xFields.h"

using namespace idisplay;
using namespace SSD1306;

static xssd1306<Stm32HalI2CTransport, 64> oled(ssd1306_default_param(64), &hi2c1, SSD1306_I2C_ADDR, i2c1Mutex);

struct HomeScreen : xScreen {
    void onKey(xKey k, xKeyAction a, xNavigator& nav) override;
    void render(iTextSurface& s) override {
        s.print("Temp: "); s.print(temperature, 1); s.putChar(kDegreeChar);
        s.printAt(0, 1, "Humidity: "); s.print(humidity, 0); s.putChar('%');
    }
} homeScreen;

struct ActiveScreen : xScreen {            // edits one yes/no setting
    xYesNoField field;
    void onEnter(xNavigator&) override { field.set(stations[stationSel].active); }
    void onKey(xKey k, xKeyAction a, xNavigator& nav) override {
        switch (field.onKey(k, a)) {
        case xFieldResult::Done:      stations[stationSel].active = field.value(); saveStations(); nav.pop(); break;
        case xFieldResult::Cancelled: nav.pop(); break;
        default: break;
        }
    }
    void render(iTextSurface& s) override { s.print("Active: "); field.render(s); }
} activeScreen;

static xMenuScreen mainMenu("Main Menu");
void HomeScreen::onKey(xKey, xKeyAction a, xNavigator& nav) { if (a == xKeyAction::Pressed) nav.push(mainMenu); }

static xGui gui(oled, homeScreen);
static xGuiButton upButton(gui, xKey::Up, xButtonConfig::autoRepeat());      // 500 ms, then every 150 ms
static xGuiButton downButton(gui, xKey::Down, xButtonConfig::autoRepeat());
static xGuiButton enterButton(gui, xKey::Enter, xButtonConfig::longPress()); // hold 600 ms = back
static xGuiButtonGroup buttons;            // the timer behind Held and Repeat

void app_init() {                          // before osKernelStart()
    mainMenu.menu().add("Station active", activeScreen);
    mainMenu.menu().addBack();
    gui.start();
    buttons.add(upButton); buttons.add(downButton); buttons.add(enterButton);
    buttons.start();                       // needs configUSE_TIMERS
}

void HAL_GPIO_EXTI_Callback(uint16_t pin) { // EXTI on both edges, pull-up, button to ground
    if (pin == UP_Pin)    upButton.onEdge(HAL_GPIO_ReadPin(UP_GPIO_Port, UP_Pin) == GPIO_PIN_RESET);
    if (pin == DOWN_Pin)  downButton.onEdge(HAL_GPIO_ReadPin(DOWN_GPIO_Port, DOWN_Pin) == GPIO_PIN_RESET);
    if (pin == ENTER_Pin) enterButton.onEdge(HAL_GPIO_ReadPin(ENTER_GPIO_Port, ENTER_Pin) == GPIO_PIN_RESET);
}

// In the sensor thread, when a reading lands:
gui.post(xGuiEvent::refresh());
```

## A clock on the display

`xTimeHHMM` holds a time of day and writes it as "HH:MM" (24 hour, zero
padded) at the column and row it was given; `xTimeHHMMSS` writes
"HH:MM:SS". `update(surface)` writes it there (`render(surface)` writes it
at the cursor instead, like the fields). It shows "--:--" until a time is
set, so a clock that has not been set yet doesn't look right.
`set(h, m[, s])` refuses values out of range; `setFromSecondsOfDay()`
takes seconds since midnight (e.g. Unix seconds `% 86400`).
`setSeparator()` changes the ':' (`' '` on alternate seconds blinks it;
0 leaves it out: "HHMM").

As with everything drawn, `update()` goes in a screen's `render()`, in
the GUI task; the thread that knows the time sets it and posts a refresh:

```cpp
xTimeHHMM clock(11, 0);                          // top right of a 16x2 LCD

void HomeScreen::render(iTextSurface& s) {
    s.print("Out ");
    s.print(weather.temperatureF, 1);
    clock.update(s);
}

// The thread with the time (an RTC alarm, SNTP), once a minute:
clock.setFromSecondsOfDay(unixSeconds % 86400);
gui.post(xGuiEvent::refresh());
```

The HD44780 driver sends only the characters that changed and the SSD1306
only the pages, so a refresh a minute (or a second) costs a digit or two
on the bus.

## An HMI from JSON

Describe the screens in JSON, and `hmi/tools/hmi_gen.py` turns them into
constant tables for `xHmi` and a page that previews them in a browser.
Every value comes from a tag, read by name through an `iTagSource`. For
the PLC tag database, that is PLCTransport's `PlcTagSource`. The same JSON
runs on a character LCD or an SSD1306, both of which are `iTextSurface`s.
Values, states and choices can be made editable fields, written back to their
tags after a confirmation (see Editable fields below).

```json
{
  "name": "plant",
  "display": {"type": "hd44780", "cols": 20, "rows": 4},
  "refreshMs": 500,
  "samples": {"tank.level": 72.46, "pump1.run": true, "sys.time": 67530},
  "screens": [
    {"id": "home", "keys": {"down": "pumps"},
     "items": [
       {"at": [0, 0], "text": "Tank"},
       {"at": [15, 0], "time": "sys.time", "format": "hhmm"},
       {"at": [0, 1], "text": "Level"},
       {"at": [8, 1], "value": "tank.level", "width": 5, "decimals": 1, "unit": " %"}
     ]},
    {"id": "pumps", "keys": {"up": "home", "back": "home"},
     "items": [
       {"at": [0, 1], "state": "pump1.run", "on": "RUN", "off": "STOP"}
     ]}
  ]
}
```

| Item | Shows |
| --- | --- |
| `text` | fixed text (printable ASCII and °) |
| `value` | a tag as a number, right-aligned (or `"align": "left"`) in `width` cells, rounded to `decimals` (0-6), then `unit`. `--` if the tag is missing or not a number; `#####` if it doesn't fit |
| `state` | `on` or `off` text: true or non-zero is on. `--` if missing |
| `choice` | the `label` of the entry in `options` (`[{"label": "AUTO", "value": 0}, ...]`) whose value the tag holds; `--` for any other |
| `time` | a tag holding seconds (since midnight, or Unix time) as `HH:MM` or `HH:MM:SS` (`"format": "hhmmss"`) |

`keys` maps `up`, `down`, `enter`, `back`, `left` and `right` to the screen
that a press opens. The first screen is home. `display` is either
`{"type": "hd44780", "cols": C, "rows": R}` or
`{"type": "ssd1306", "height": 64}` (21x8 cells; 32 gives 21x4).

The generator rejects anything that doesn't fit and names where it is:
an item past the edge of the display, two items that overlap, a key that
leads to no screen, a character the display can't show, more than 64
tags, or an unknown key (a misspelled `"decimal"`, say).

```
python3 iDisplay/hmi/tools/hmi_gen.py plant.json --out-dir Core/Src/hmi
```

That writes the following files:

- `plant_hmi.h` and `plant_hmi.cpp`: `extern const idisplay::xHmiLayout plant_hmi`, all const and kept in flash. The example's tables are about 2 KB, and `xHmi` is about 4.8 KB of code and 332 bytes of RAM (Cortex-M4, -Os). In STM32CubeIDE, run the script when the JSON changes and compile the `.cpp` with the application. With CMake, `idisplay_add_hmi(app plant.json)` does it at build time.
- `plant_preview.html`: the HMI drawn dot by dot with the display's 5x7 font. The JSON is embedded in the page. You can click the keys or use the arrow keys, Enter and Escape, and choose the display's colours. Values come from the JSON's `samples` (editable on the page) or, in **Live** mode, from the device's `GET /api/tags?names=...` every `refreshMs`. For Live mode, serve the page from the device: upload it through `/files.html` and open it there. A page opened from disk, or from another server, can't read the device, because the web server sends no CORS headers (it would have to allow other sites to read the tags). The address field is there for a proxy, or for a server that does allow it.

On the device:

```cpp
#include "plant_hmi.h"
#include "PlcTagSource.h"                 // PLCTransport

static PlcTagSource tags(registry);       // the PLC tag database
static xHmi hmi(plant_hmi, tags);         // the home screen
static xGui gui(lcd, hmi);

hmi.setPin(xHmiLevel::Operator, "2580");  // if fields have levels; never in the JSON
hmi.setAudit(logWrite, nullptr);          // who wrote what
static xGuiTicker ticker(gui, plant_hmi.refreshMs);

gui.start();
ticker.start();                           // posts a refresh every 500 ms
```

The ticker only posts refreshes into the GUI's one-slot queue; it doesn't draw anything. A refresh that arrives while a key is waiting is dropped. On each refresh `xHmi` reads its tags and redraws, and the HD44780 and SSD1306 drivers send only the characters (or pages) that changed. A tag that isn't in the database shows as `--`, and `xHmi` looks for it again on each redraw, so tags registered after the GUI starts are picked up. `missingCount()` and `missing(i)` name the tags it can't find.

### Editable fields

A `value`, `state` or `choice` with an `"edit"` is a field the operator can
change:

```json
{"at": [10, 0], "value": "tank.setpoint", "width": 5, "decimals": 1, "unit": " %",
 "edit": {"label": "Level setpoint", "min": 0, "max": 100, "step": 0.1, "level": "operator"}},
{"at": [10, 1], "choice": "pump1.mode", "options": [{"label": "AUTO", "value": 0}, {"label": "HAND", "value": 1}],
 "edit": {"label": "Pump 1 mode", "level": "operator"}},
{"at": [15, 1], "state": "pump1.enable", "on": "ON", "off": "OFF", "edit": {"label": "Pump 1 enable"}}
```

On the panel, on a screen with fields:

| Keys | What happens |
| --- | --- |
| Enter | picks the first field: inverse on an OLED, the blinking cursor on an LCD, and its label on the last row |
| Up / Down, Back | the previous / next field; Back stops picking |
| Enter | edits the picked field, starting from the tag's value. A field with a `level` first asks for that level's 4 digit PIN (Up/Down change a digit, Enter takes it, Back goes back one), unless it is unlocked already. An engineer PIN unlocks operator fields too. Three wrong PINs lock PIN entry for 60 s |
| Up / Down | change the value: a number by `step` (on auto-repeat too; after ten repeats, ten steps at a time), never outside `min`..`max`; a state flips; a choice moves through its list. Back drops the edit |
| Enter | if nothing changed, back to picking. Otherwise the whole screen asks `Write 75.3 %?` (and shows the old value on a 4 row display), with `>No` picked |
| Up / Down, Enter | choose Yes or No and answer. Yes writes and shows `Written`, or `Refused` if the tag source refused it (a read-only tag, a value its type can't hold); No goes back to the edit |

Some things to know:

- **Leaving an edit:** an edit or pick left alone for `editTimeoutMs` (30 s by default) is dropped, unwritten.
- **Unlock time:** an unlock ends `unlockTimeoutMs` (2 min) after the last key, and when the GUI goes Home. A lockout doesn't end on Home.
- **Timeouts need the ticker:** both are counted in refreshes.
- **Audit:** every write, accepted or not, goes to the audit callback with the tag, its old and new value, and the level unlocked.
- **No PIN set:** a level with no PIN set can't be unlocked, so its fields can't be edited (`Locked`).
- **Value written:** the value written is exactly what the field showed, rounded to its decimals: 75.3, not 75.30000000000001.

The generator also refuses fields that can't work:
- a screen with fields that maps `enter` (Enter edits there);
- a field on the last row (the status line while editing);
- a display of one row;
- a value without `min`, `max` and `step`, or with `max - min` not a whole number of steps;
- `min` or `step` not exact at the field's decimals;
- `min` or `max` too wide for the field;
- more than 16 fields on a screen.

The PINs never come from the JSON: the application sets them. The JSON's
optional `"samplePins": {"operator": "1111"}` is only for the preview and the
tests.

In the preview, fields edit the same way, using the sample PINs. In Samples mode
a confirmed edit changes the sample. In Live mode the preview never writes to
the device: Yes shows `Refused`, and the page says why. Writes from a browser go
through the device's own page, with its login and allow-list.

How numbers are drawn (rounding half away from zero, `--`, `#`, `-0` shown as `0`) is the same on the device and in the page; a test checks the two against each other. The one difference in Live mode is that the web API sends REAL values with 6 significant digits, so a value right at a rounding boundary can come out one digit different. The device does its number formatting in `double`, which the M4's FPU doesn't do in hardware. That doesn't matter for a few dozen values a refresh.

## Character LCDs

`hd44780<TTransport, COLS, ROWS>` is the same kind of driver as the SSD1306 one: an
`iTextSurface` and an `iDisplayDevice`, so every screen, menu and field above runs on it
unchanged. Swap the display and nothing else:

```cpp
#include "xhd44780.h"
using namespace HD44780;

static xhd44780<Stm32HalI2CTransport, 20, 4> lcd(hd44780_pcf8574_param(), &hi2c1, HD44780_PCF8574_ADDR, i2c1Mutex);
// or Adafruit's backpack:
// static xhd44780<Stm32HalI2CTransport, 16, 2> lcd(hd44780_adafruit_backpack_param(), &hi2c1, HD44780_MCP23008_ADDR, i2c1Mutex);
static xGui gui(lcd, homeScreen);
```

- **What goes on the bus.** It keeps the characters in RAM and sends, row by row, only the
  run that changed.
- **No inverse.** A selected menu row is still marked with `>`. The character being edited
  in a text field gets the LCD's blinking cursor; that's what `iTextSurface::showEditCursor()`
  is for.
- **Characters.** The degree sign (`kDegreeChar`) is sent as the LCD's own. `defineChar(slot, rows)`
  sets up to eight custom characters, shown by characters 1–7 (8 for slot 0).
- **Other settings.** `setBacklight()` and `setDisplayOn()`.
- **Pin mapping.** It's a parameter, so a backpack wired differently only needs its own
  `hd44780_param_t`.
- **Speed.** Each character is six expander bytes, and the I2C bus time stands in for the
  HD44780's 40 µs instruction delay, so run the bus at 400 kHz or slower. A full 20-character
  row takes about 3 ms at 400 kHz.
- **Not supported.** The direct GPIO wiring and the backpack's SPI (74HC595) side.

## A serial terminal: the HMI, the log and a shell

A UART can carry the same GUI as the panel, on a laptop running PuTTY,
`screen`, minicom or Tera Term (anything VT100, set to UTF-8). Each piece is
optional:

| Class | What it is |
| --- | --- |
| `xTerminal<COLS, ROWS, LOG_ROWS, LOG_COLS>` (`terminal/`) | an `iDisplayDevice` over any `iTransport`. The surface is the panel's size, framed by default, with an optional pane of log lines below it. It sends only the cells that changed (cursor moves, `ESC[7m` inverse, the degree sign as UTF-8). Its two 128 byte buffers take turns, so the UART can send from one while the other is filled. After `stuckMs` (1 s) of refused writes it fails, backs off for 2 s, then repaints everything. |
| `xTerminalKeys` | the terminal's keyboard as keys: arrows, Enter, Backspace/Delete (and Esc twice) as Back, Ctrl-L to repaint. Attach it to the UART. |
| `xDisplayMirror` (`inc/`) | one GUI on two displays, the panel and the terminal, given to `xGui` as one display. A display that has failed (an unplugged terminal) doesn't hold up the other. |
| `xLogLines<LINES, WIDTH>` | the last lines of a text log, fed by the debug log's tap (`dbg::setTap`, itransport's `DebugLog.h`). Shown in the terminal's pane, on a screen (`xLogScreen`: Up/Down scroll back, Left/Right sideways, Back pops), or by the shell. |
| `xShell` | a command line on a UART of its own (or the same one, without the terminal): `help`, `tags`, `get`, `set`, `pin`, `lock`, `log [n]`. |
| `xLabel`, `xCell`, `xCellScreen` (`hmi/`) | readings laid out in C++ rather than JSON. An `xLabel` is a caption, a value and a unit on one row; its value comes from a variable, a function (a sensor through `Thermometer`, `Barometer`...) or a tag. An `xCell` is a block of labels with an optional title; `xCellScreen` scrolls cells that have more labels than rows. |
| `xTagTable` (`hmi/`) | the application's own variables (and functions) as an `iTagSource`, for an HMI, labels or the shell without a PLC tag database. Writes must fit the variable's type exactly. |

```cpp
#include "xTerminal.h"
#include "xTerminalKeys.h"
#include "xDisplayMirror.h"
#include "xLogLines.h"
#include "xShell.h"

static xLogLines<8, 48> logLines;                       // the debug log's last lines
static void sleepMs(uint32_t ms) { osDelay(ms); }

static xTerminalConfig termConfig() {
    xTerminalConfig c;
    c.sleep = sleepMs;                                  // while the UART is busy
    c.log = &logLines;
    return c;
}
static xTerminal<20, 4, 6, 48> term(debugUart, termConfig());   // the panel's 20x4, a 6 line log pane
static xDisplayMirror both(lcd, term);
static xGui gui(both, hmi);
static xTerminalKeys keys(
    [](xKey k, xKeyAction a, void* g) { static_cast<xGui*>(g)->post(xGuiEvent::keyEvent(k, a)); }, &gui,
    [](void* t) { static_cast<xTerminalBase*>(t)->redraw(); }, &term);

static xShell shell(shellUart, hmi, &logLines, "plant");     // another UART

// setup:
dbg::begin(nullptr, port);                              // no UART of its own: the log goes to the tap
dbg::setTap(xLogLinesBase::tap, &logLines);
debugUart.setRxSink(keys);
gui.start(); ticker.start();
shell.begin();
// a low priority thread:  for (;;) { dbg::poll(); shell.poll(osKernelGetTickCount()); osDelay(10); }
```

A shell session:

```
plant shell: help for the commands
> tags
tank.level = 72.5 %
tank.setpoint = 75.0 %  [0.0..100.0 step 0.1, operator]
pump1.mode = AUTO  [AUTO|HAND|OFF, operator]
...
> set tank.setpoint 80.3
locked: pin first (operator)
> pin ****
unlocked: operator
op> set tank.setpoint 80.35
not allowed: tank.setpoint = 75.0 %  [0.0..100.0 step 0.1, operator]
op> set tank.setpoint 80.3
written: tank.setpoint = 80.3 %
```

`set` follows the panel's rules exactly (`xHmi::fieldAccepts`):

- only fields the JSON marks editable;
- within `min`..`max`, in whole steps from `min`, with no more decimals than the field shows;
- states as their on/off text, `on`/`off`, `true`/`false` or 1/0, and choices by label or value;
- the panel's PINs (`setPin`), three wrong ones locking the shell out for 60 s, and an unlock that ends `unlockTimeoutMs` after the last command;
- the panel's audit callback, called from the shell's thread.

The shell keeps its own unlock and lockout, separate from the panel's. A PIN is
echoed as stars. The tag source is read from two threads, the GUI's and the
shell's: PLCTransport's `PlcTagSource` allows that (its registry has a lock);
give an `xTagTable` `setLock()`.

RAM on a Cortex-M4:

| Class | Bytes |
| --- | --- |
| `xTerminal<20, 4>` | 612 |
| `xTerminal<20, 4, 6, 40>` | 1388 |
| `xShell` | 968 |
| `xLogLines<8, 48>` | 476 |
| `xLabel` | 40 |
| `xCell` | 20 |

## Porting from FeatherM0_Davis_ISS_Ethernet

These classes started in that sketch's `.ino`. The screens specific to
the weather station stay in the application. What changed:

| Sketch | iDisplay |
|---|---|
| `xDisplay`, with `init()` / `update()` / `saveDisplay()` | `xScreen`, with `onEnter()` / `render(surface)`; saving happens in `onKey()` when a field returns `Done` |
| Each screen's `init()` reassigns `up/down/enter.button_press_handler` | `xScreen::onKey(key, action, nav)`; buttons don't know about screens |
| `xButtonHandlerTask` calls handlers, which change `TheDisplay->TheMenu` | Buttons only post to the GUI queue; screens change only in the GUI task |
| `xDisplayEvent{DISPLAY_SET, xDisplay*}` | `xGuiEvent::show/push/pop/home(screen)`, or `nav.push(...)` from a screen |
| `SetDefaultDisplay()` | `nav.home()` (or `gui.post(xGuiEvent::home())`) |
| `RefreshTimer` redraw every 5 s | `gui.post(xGuiEvent::refresh())` when there is new data |
| `xMenu` with `String` items, 8 max, `AddMenuItemFunction/Submenu` | `xMenu` with `const char*`, 16 max, `add(text, screen)` / `add(text, action, ctx)` / `addBack()` |
| `YNField`, `Choice`, `TextField` | `xYesNoField`, `xChoiceField`, `xTextField` / `xTextFieldN<N>` |
| `oled.print(...)` on a global `Adafruit_FeatherOLED` | `render(iTextSurface& s)`: `s.print(...)`; `s.graphics()` for pixels |
| One copied ISR per button (`xUp`, `xDown`, `xEnter`) | One `xGuiButton` per pin; the ISR passes it the pin level |
| `BUTTON_HELD` (declared, never sent) | `Held` (long press) and `Repeat` (auto-repeat), from `xGuiButtonGroup`'s timer |
| `DisplayTimeout` (declared, never used) | `gui.core().setIdleHome(refreshes)`: home after that many ticker refreshes with no key |
| Password `TextField` drawn in clear | `xTextField::setMask('*')`: only the character being edited shows |

For a password (a Wi-Fi network's, say), mask the field and give it the
characters a password may use:

```cpp
static xTextFieldN<64> password(xTextField::kCharsetPrintable);   // 63 characters
password.setMask('*');
password.setCommandGlyphs('\x01', '\x02');   // '<' and '>' are in the set: see below
```

`kCharsetPrintable` holds every printable ASCII character, so the delete and
end commands need glyphs outside it. Only an HD44780 can draw those, as
two custom characters (`defineChar(1, ...)`, `defineChar(2, ...)`); the 5x7
font (OLED) and the terminal draw both as `?`, so delete and end can't be
told apart there. On those, use a charset without `<` and `>` and keep the
default glyphs.

To go back to the home screen when the panel is left alone, set an idle
timeout on the GUI before starting it, in refreshes of the ticker:

```cpp
gui.core().setIdleHome(60000 / plant_hmi.refreshMs);   // a minute
gui.start(); ticker.start();
```

Any other event (a key, including a repeat or a release, or a screen
opened from another thread) starts the count again. At home nothing
happens.

Problems in the sketch's version that this fixes:

- **Queue calls in interrupts.** The button interrupts called `xQueueSend(..., 1000)`, which isn't allowed there. `xGuiButton` posts with a zero timeout, which CMSIS-RTOS2 allows from an interrupt.
- **Releases.** Up and Down counted any edge that wasn't a press as a release.
- **Two tasks changing the same menu.** The button task changed menu state while the display task drew it.
- **Menu scrolling.** `EndLine` never moved, and every item from `FirstLine` on was drawn.
- **Submenus.** Choosing a submenu entry did nothing.
- **Text field bounds.** `TextField` read past `CharList`, let the cursor reach 64 in a 64-byte buffer, and drew only 32 characters.
- **Bus held while drawing.** The I2C semaphore was held for the whole redraw. Now drawing is RAM-only, and the transport takes the bus once per transfer.
- **A stopped display stopped the GUI.** A display that stopped responding left the display task waiting on the bus. Now it fails after the 100 ms bus timeout, the GUI carries on, and the display powers up again by itself.

## Building and testing

```
cmake -S iDisplay -B build -DSENSOR_FW_HARDWARE=HOST -DITRANSPORT_BUILD_WIRINGPI=OFF -DSENSOR_FW_BUILD_TESTS=ON
cmake --build build && ctest --test-dir build
```

There are nine host tests (plus itransport's):

- **`ssd1306_test`** runs the driver against a simulated SSD1306 RAM in three ways: behind a bare `ISensorTransport`, behind the real `I2CTransport`, and over SPI with a D/C pin. It covers the power-up sequence, sending only changed pages, settings, an unplugged chip and recovery, a stuck bus, a refused bus, 128x32, rotation, the SH1106 offset, the tick rollover, and `xssd1306`'s sleeps.
- **`hd44780_test`** runs the driver against a simulated HD44780 that only sees its pins
  through a simulated PCF8574, or an MCP23008 behind the real `I2CTransport`. The simulated
  LCD starts in 8-bit mode, takes nibbles as E falls, and flags any instruction sent too early
  (the 40 ms power-up, 4.1 ms after the first reset nibble, during a clear) and any RS or data
  change at an E edge. It covers 20x4, 16x2, 16x1 and 40x2, sending only what changed, the edit
  cursor, backlight, display off, custom characters, an unplugged backpack and recovery, a
  stuck or refused bus, the tick rollover, and `xhd44780`'s sleeps. Breaking the driver's
  timing, nibble order or MCP23008 setup on purpose makes it fail.
- **`gui_test`** covers text and canvas drawing, the screen stack, menu scrolling and navigation, the three fields, button debouncing, long press and auto-repeat (including the tick rollover and a
  late tick), `Held`/`Repeat` in menus and fields, and `xGui` and `xGuiButtonGroup` over a simulated
  one-slot queue and timer. That last part includes dropped presses and repeats, refresh, and a failed display.
- **`hmi_test`** draws the example HMI (`hmi/examples/plant.json`, generated at build time) through `xHmi`. It checks the four screens cell by cell, the number formatting (rounding, `-0`, NaN, too long), missing and late tags, failed reads, Unix seconds, keys through `xGui`'s queue, and `xGuiTicker`. For the fields it checks picking, the PIN (wrong, right, engineer over operator, lockout, none set), steps and auto-repeat, limits, the question, Written, Refused and No value, the audit, and both timeouts.
- **`hmi_render_test`** (needs node) runs the HMI code and layout embedded in the generated preview page against `hmi_test --dump`, for 600 sets of values. It draws every screen (2400) and runs a random key script on each set (600 of them: presses, auto-repeat, PINs right and wrong, edits answered Yes and No, timeouts). Characters, inverse cells, the cursor and the values written must all match the device's. Changes made to the page's code on purpose, such as a different repeat threshold, step rounding, Yes picked first, or an operator PIN accepted for an engineer field, are caught.
- **`hmi_gen_test`** (Python) checks what the generator accepts and what it rejects, with each error message.
- **`terminal_test`** replays what `xTerminal` sends on a VT100 model that accepts only the sequences it may send, through a UART that reads each buffer only when its send finishes, so a buffer changed while it is going out shows up as a wrong screen. It checks the frame, minimal updates (byte for byte), inverse, the degree sign, a 400-cell update across several buffers, a stuck UART (failure at 1 s, the backoff, the repaint), redraw, the log pane, the keys, and `xDisplayMirror` with the terminal under `xGui`. It also covers `xLogLines` and `xLogScreen`.
- **`shell_test`** runs `xShell` over the example HMI: every command, `set`'s rules, PINs, the lockout and the unlock timeout, the audit, line editing (Backspace, Ctrl-C, arrows, a PIN typed as stars), a typed burst past the input ring, and a listing much longer than the output ring with the UART stuck.
- **`cell_test`** covers `xTagTable` (every type's limits, getters, read-only, the lock), `xLabel` (variables, functions, tags, NaN, too long), `xCell`, `xCellScreen` and `xHmi::fieldAccepts`.

`hmi/test/hmi_preview_ui_test.cjs` drives the preview page in headless
Chromium against a stand-in for `/api/tags`. Run it with
`NODE_PATH=$(npm root -g) node hmi/test/hmi_preview_ui_test.cjs build/hmi_plant/plant_preview.html`;
it needs playwright.

Not yet run on hardware. The SSD1306 sequence comes from the datasheet.
The sequences the terminal sends are the common VT100/ANSI ones (general
knowledge), checked against the VT100 model in its test. It has also run in
PuTTY on Windows (115200 over the ST-LINK's virtual COM port, UTF-8), on the
NUCLEO-L432KC sensor bring-up on 2026-10-19: an `xTerminal<40, 7, 14, 79>` with
an `xCell` of five `xLabel`s under `xGui`. The frame, the inverse title, the
degree sign, the updates and the log pane drew correctly, and Ctrl-L
repainted. The arrow keys had nothing to do on that screen, so whether they
reach `xTerminalKeys` from PuTTY hasn't been seen. A `> ` prompt on the cell's
last row took typing and Backspace (the owner's report); whether that line is
`xShell` or the bring-up's own command line wasn't checked here. `xShell`'s
commands and `xDisplayMirror` have run only in the tests.
