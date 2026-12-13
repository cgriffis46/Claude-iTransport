#include "ProgramConsole.h"
#include <stdio.h>
#include <string.h>

namespace upy {

using PR = idisplay::iPrograms::Result;

PR ProgramConsole::beginUpload(const char* name, uint32_t bytes) {
    if (!validName(name)) return PR::BadName;
    if (uploading_) store_.abortWrite();
    const PR r = store_.beginWrite(name, bytes);
    uploading_ = r == PR::Ok;
    return r;
}

PR ProgramConsole::uploadData(const uint8_t* data, size_t n) {
    if (!uploading_) return PR::Failed;
    const PR r = store_.write(data, n);
    if (r != PR::Ok) { store_.abortWrite(); uploading_ = false; }
    return r;
}

PR ProgramConsole::finishUpload() {
    if (!uploading_) return PR::Failed;
    uploading_ = false;
    const PR r = store_.commit();
    if (r != PR::Ok) store_.abortWrite();
    return r;
}

void ProgramConsole::cancelUpload() {
    if (uploading_) store_.abortWrite();
    uploading_ = false;
}

PR ProgramConsole::remove(const char* name) {
    if (!validName(name)) return PR::BadName;
    return store_.remove(name);
}

bool ProgramConsole::exists(const char* name) {
    idisplay::xProgramInfo p;
    for (uint16_t i = 0; store_.entry(i, p); ++i) {
        if (strcmp(p.name, name) == 0) return true;
    }
    return false;
}

PR ProgramConsole::run(const char* name) {
    if (!validName(name)) return PR::BadName;
    if (!exists(name)) return PR::NotFound;
    return runner_.start(name);
}

namespace {
const char* endText(const RunnerStatus& s) {
    if (s.notFound) return "couldn't open it";
    return resultName(s.last);
}
// Seconds, rounded down, as "12 s" or "0.4 s".
void secs(char* out, size_t cap, uint32_t ms) {
    if (ms < 10000) snprintf(out, cap, "%lu.%lu s", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100));
    else snprintf(out, cap, "%lu s", (unsigned long)(ms / 1000));
}
}  // namespace

bool ProgramConsole::statusLine(uint16_t i, char* out, size_t cap) {
    RunnerStatus s;
    runner_.status(s);
    // The lines that apply, numbered in turn.
    uint16_t shown = 0;
    for (uint16_t k = 0; k < 5; ++k) {
        if (candidate(s, k, out, cap) && shown++ == i) return true;
    }
    return false;
}

bool ProgramConsole::candidate(const RunnerStatus& s, uint16_t i, char* out, size_t cap) {
    const bool active = s.state != RunnerStatus::State::Idle;
    const bool any = active || s.ranBefore;
    char t[24];
    switch (i) {
    case 0:
        if (s.state == RunnerStatus::State::Running) {
            secs(t, sizeof t, s.nowMs - s.startedMs);
            snprintf(out, cap, "program %s: running %s", s.program, t);
        } else if (s.state == RunnerStatus::State::Starting) {
            snprintf(out, cap, "program %s: starting", s.program);
        } else if (s.state == RunnerStatus::State::Stopping) {
            snprintf(out, cap, "program %s: stopping", s.program);
        } else if (s.ranBefore) {
            secs(t, sizeof t, s.endedMs - s.startedMs);
            snprintf(out, cap, "no program runs; last: %s, %s after %s", s.program, endText(s), t);
        } else {
            snprintf(out, cap, "no program has run");
        }
        return true;
    case 1:
        if (!any || s.notFound) return false;
        if (s.budgetMs != 0) {
            snprintf(out, cap, "passes %lu, %lu over the budget of %lu ms, last %lu ms, longest %lu ms",
                     (unsigned long)s.stats.passes, (unsigned long)s.stats.overruns, (unsigned long)s.budgetMs,
                     (unsigned long)s.stats.lastPassMs, (unsigned long)s.stats.longestPassMs);
        } else {
            snprintf(out, cap, "passes %lu (no budget), last %lu ms, longest %lu ms", (unsigned long)s.stats.passes,
                     (unsigned long)s.stats.lastPassMs, (unsigned long)s.stats.longestPassMs);
        }
        return true;
    case 2:
        if (!any || s.notFound) return false;
        snprintf(out, cap, "tags: %lu reads, %lu writes, %lu refused", (unsigned long)s.stats.reads,
                 (unsigned long)s.stats.writes, (unsigned long)s.stats.writesRefused);
        return true;
    case 3:
        if (!any || s.notFound) return false;
        if (s.stats.heapTotal == 0) {
            snprintf(out, cap, "heap: most %lu B used so far", (unsigned long)s.stats.heapUsedPeak);
        } else {
            snprintf(out, cap, "heap: %lu of %lu B used at the end, most %lu B", (unsigned long)s.stats.heapUsed,
                     (unsigned long)s.stats.heapTotal, (unsigned long)s.stats.heapUsedPeak);
        }
        return true;
    case 4:
        if (active || !s.ranBefore || s.lastError[0] == 0) return false;
        if (!s.notFound && (s.last == upy::Result::Done || s.last == upy::Result::Stopped)) return false;
        snprintf(out, cap, "error: %s", s.lastError);
        return true;
    default:
        return false;
    }
}

}  // namespace upy
