#include "xHmi.h"
#include <math.h>
#include <string.h>
#include "xTime.h"

namespace idisplay {

xHmi::xHmi(const xHmiLayout& layout, iTagSource& source) : layout_(layout), source_(source) {
    for (uint16_t i = 0; i < kMaxTags; ++i) handles_[i] = -1;
}

bool xHmi::showScreen(uint8_t index) {
    if (index >= layout_.screenCount) return false;
    screen_ = index;
    return true;
}

bool xHmi::showScreen(const char* id) {
    if (id == nullptr) return false;
    for (uint8_t i = 0; i < layout_.screenCount; ++i)
        if (strcmp(layout_.screens[i].id, id) == 0) return showScreen(i);
    return false;
}

void xHmi::rebind() {
    for (uint16_t i = 0; i < layout_.tagCount && i < kMaxTags; ++i) handles_[i] = source_.find(layout_.tags[i]);
}

uint16_t xHmi::missingCount() const {
    uint16_t n = 0;
    for (uint16_t i = 0; i < layout_.tagCount; ++i)
        if (i >= kMaxTags || handles_[i] < 0) ++n;
    return n;
}

const char* xHmi::missing(uint16_t which) const {
    for (uint16_t i = 0; i < layout_.tagCount; ++i)
        if ((i >= kMaxTags || handles_[i] < 0) && which-- == 0) return layout_.tags[i];
    return nullptr;
}

void xHmi::onEnter(xNavigator& nav) {
    (void)nav;
    screen_ = 0;
    rebind();
}

void xHmi::onKey(xKey key, xKeyAction action, xNavigator& nav) {
    (void)nav;
    if (action != xKeyAction::Pressed || (uint8_t)key >= kHmiKeys || screen_ >= layout_.screenCount) return;
    const uint8_t to = layout_.screens[screen_].keys[(uint8_t)key];
    if (to != kHmiNoScreen) showScreen(to);
}

bool xHmi::bound(uint16_t tag) {
    if (tag >= layout_.tagCount || tag >= kMaxTags) return false;
    if (handles_[tag] < 0) handles_[tag] = source_.find(layout_.tags[tag]);
    return handles_[tag] >= 0;
}

bool xHmi::readTag(uint16_t tag, xTagValue& v) {
    v = xTagValue::none();
    return bound(tag) && source_.read(handles_[tag], v) && v.kind != xTagValue::Kind::None;
}

size_t xHmi::formatNumber(double v, uint8_t decimals, char* out, size_t cap) {
    if (cap == 0) return kTooLong;
    out[0] = 0;
    if (!isfinite(v)) {
        if (cap < 3) return kTooLong;
        out[0] = '-'; out[1] = '-'; out[2] = 0;
        return 0;
    }
    if (decimals > 6) decimals = 6;
    double p = 1;
    for (uint8_t i = 0; i < decimals; ++i) p *= 10;
    const double a = fabs(v) * p;
    if (a >= 1e15) return kTooLong;
    const uint64_t u = (uint64_t)floor(a + 0.5);    // half away from zero; below 2^53, so exact

    char digits[24];
    size_t n = 0;
    uint64_t r = u;
    do { digits[n++] = (char)('0' + r % 10); r /= 10; } while (r != 0);
    while (n < (size_t)decimals + 1) digits[n++] = '0';     // 0.05, not .05

    const bool neg = v < 0 && u != 0;                       // no "-0.0"
    const size_t len = n + (neg ? 1 : 0) + (decimals ? 1 : 0);
    if (len + 1 > cap) return kTooLong;
    size_t k = 0;
    if (neg) out[k++] = '-';
    while (n > 0) {
        if (decimals && n == decimals) out[k++] = '.';
        out[k++] = digits[--n];
    }
    out[k] = 0;
    return k;
}

static void fill(iTextSurface& s, char c, uint8_t n) {
    for (uint8_t i = 0; i < n; ++i) s.putChar(c);
}

// text in width cells: right or left aligned, the rest spaces.
static void aligned(iTextSurface& s, const char* text, size_t len, uint8_t width, xHmiAlign align) {
    const uint8_t pad = len < width ? (uint8_t)(width - len) : 0;
    if (align == xHmiAlign::Right) fill(s, ' ', pad);
    for (size_t i = 0; i < len; ++i) s.putChar(text[i]);
    if (align == xHmiAlign::Left) fill(s, ' ', pad);
}

void xHmi::drawValue(iTextSurface& s, const xHmiItem& it) {
    char buf[24];
    size_t n;
    xTagValue v;
    if (!readTag(it.tag, v)) {
        buf[0] = '-'; buf[1] = '-'; buf[2] = 0;
        n = 2;
    } else if (v.kind == xTagValue::Kind::Bool) {
        buf[0] = v.b ? '1' : '0'; buf[1] = 0;
        n = 1;
    } else {
        n = formatNumber(v.number, it.decimals, buf, sizeof buf);
        if (n == 0) n = 2;                                  // "--"
    }
    if (n == kTooLong || n > it.width) fill(s, '#', it.width);
    else aligned(s, buf, n, it.width, it.align);
    if (it.unit) s.print(it.unit);
}

void xHmi::drawState(iTextSurface& s, const xHmiItem& it) {
    xTagValue v;
    const char* text = "--";
    if (readTag(it.tag, v)) {
        const bool on = v.kind == xTagValue::Kind::Bool ? v.b : (v.number != 0 && !isnan(v.number));
        text = on ? it.on : it.off;
        if (text == nullptr) text = "";
    }
    const size_t len = strlen(text);
    aligned(s, text, len < it.width ? len : it.width, it.width, xHmiAlign::Left);
}

void xHmi::drawTime(iTextSurface& s, const xHmiItem& it) {
    xTimeHHMMSS hms(it.col, it.row);
    xTimeHHMM hm(it.col, it.row);
    xTimeHHMM& t = it.seconds ? hms : hm;
    xTagValue v;
    if (readTag(it.tag, v) && v.kind == xTagValue::Kind::Number && isfinite(v.number) && v.number >= 0)
        t.setFromSecondsOfDay((uint32_t)fmod(floor(v.number), 86400.0));
    t.update(s);
}

void xHmi::render(iTextSurface& s) {
    if (screen_ >= layout_.screenCount) return;
    const xHmiScreen& sc = layout_.screens[screen_];
    for (uint16_t i = 0; i < sc.itemCount; ++i) {
        const xHmiItem& it = sc.items[i];
        s.setCursor(it.col, it.row);
        switch (it.kind) {
        case xHmiKind::Text:  s.print(it.text); break;
        case xHmiKind::Value: drawValue(s, it); break;
        case xHmiKind::State: drawState(s, it); break;
        case xHmiKind::Time:  drawTime(s, it); break;
        }
    }
}

} // namespace idisplay
