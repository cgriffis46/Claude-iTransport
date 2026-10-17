#pragma once
#include <stddef.h>
#include <stdint.h>
#include "xScreen.h"
#include "xHmiLayout.h"
#include "iTagSource.h"

namespace idisplay {

// A whole HMI as one xScreen: draws the current screen of a layout
// (xHmiLayout, made by hmi_gen.py) with values read from an iTagSource,
// and moves between the layout's screens on the keys it gives them.
// It is the GUI's home screen:
//
//   static PlcTagSource tags(registry);           // PLCTransport
//   static xHmi hmi(plant_hmi, tags);             // plant_hmi from plant.json
//   static xGui gui(lcd, hmi);
//   static xGuiTicker ticker(gui, plant_hmi.refreshMs);
//   gui.start(); ticker.start();
//
// Like every screen, it only draws in render(), in the GUI task; the
// ticker's refreshes (or a data thread's) are what make it redraw. The
// HD44780 and SSD1306 drivers send only what changed, so redrawing
// everything each time is cheap on the bus.
//
// How a value is shown (the browser preview does the same):
//   Value  the number rounded to its decimals (half away from zero), in
//          width cells, right-aligned unless asked otherwise. Too long
//          for its width: '#' in every cell. Unknown tag, failed read or
//          not a number (NaN, infinite): "--". A bool is 1 or 0.
//   State  on or off text, left-aligned in its width; unknown: "--".
//   Time   seconds modulo a day as HH:MM or HH:MM:SS; unknown or
//          negative: dashes (xTimeHHMM).
//
// RAM: a handle per tag (tagCount, at most kMaxTags) and the screen
// number.
class xHmi : public xScreen {
public:
    static constexpr uint16_t kMaxTags = 64;

    xHmi(const xHmiLayout& layout, iTagSource& source);

    // The screen shown, by index or id. False: no such screen.
    uint8_t current() const { return screen_; }
    bool showScreen(uint8_t index);
    bool showScreen(const char* id);

    // Tags the source doesn't have (yet): how many, and their names.
    uint16_t missingCount() const;
    const char* missing(uint16_t i) const;

    // Finds the tags again (after the source changed, say).
    void rebind();

    void onEnter(xNavigator& nav) override;
    void onKey(xKey key, xKeyAction action, xNavigator& nav) override;
    void render(iTextSurface& s) override;

    // The number as a Value item shows it, into out, ending in 0, before
    // it is aligned in its width. Returns its length; 0 (and "--") when v
    // is NaN or infinite; kTooLong when it doesn't fit in cap - 1
    // characters or is 1e15 or more once scaled by its decimals. Public
    // for tests.
    static constexpr size_t kTooLong = (size_t)-1;
    static size_t formatNumber(double v, uint8_t decimals, char* out, size_t cap);

private:
    bool bound(uint16_t tag);
    void drawValue(iTextSurface& s, const xHmiItem& it);
    void drawState(iTextSurface& s, const xHmiItem& it);
    void drawTime(iTextSurface& s, const xHmiItem& it);
    bool readTag(uint16_t tag, xTagValue& v);

    const xHmiLayout& layout_;
    iTagSource& source_;
    int32_t handles_[kMaxTags];
    uint8_t screen_ = 0;
};

} // namespace idisplay
