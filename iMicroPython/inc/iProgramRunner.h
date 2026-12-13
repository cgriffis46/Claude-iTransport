// The thread that runs user programs, as the console sees it: start one by
// name, stop it, and what it is doing. hw/freertos/xMpThread is one.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "MpRunner.h"
#include "iPrograms.h"

namespace upy {

struct RunnerStatus {
    enum class State : uint8_t {
        Idle,       // nothing runs
        Starting,   // asked for, being opened and loaded
        Running,
        Stopping,   // stop() asked, not yet ended
    };
    State state = State::Idle;
    char program[idisplay::xProgramInfo::kMaxName + 1] = {};   // running, or the last one
    bool ranBefore = false;          // something has run (last, endedMs valid)
    Result last = Result::Done;      // the last run's end
    bool notFound = false;           // ... or it couldn't be opened
    uint32_t startedMs = 0;
    uint32_t endedMs = 0;
    uint32_t nowMs = 0;
    uint32_t budgetMs = 0;
    Stats stats;                     // the runner's, copied word by word
    char lastError[128] = {};        // the last failed run's last line
};

class iProgramRunner {
public:
    using PResult = idisplay::iPrograms::Result;

    virtual ~iProgramRunner() = default;
    // Ok (asked; the thread opens it), Running (one already runs), Busy (one
    // is stopping), BadName.
    virtual PResult start(const char* name) = 0;
    // Ok (asked; it stops at its next branch), NotRunning.
    virtual PResult stop() = 0;
    virtual void status(RunnerStatus& out) const = 0;
};

}  // namespace upy
