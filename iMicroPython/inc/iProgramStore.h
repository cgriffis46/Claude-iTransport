// Where user programs (.mpy files) are kept: listed, uploaded whole, read
// while one loads, removed. LittleFsProgramStore (storage/) keeps them on
// LittleFS; a test keeps them in RAM.
//
// Two threads use a store: the console's (list, upload, remove) and the
// program's (read while it loads). A store takes its own lock per call.
// One reader and one writer at a time. A program open for reading isn't
// replaced or removed (Busy): the program thread only reads while loading.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "iPrograms.h"

namespace upy {

class iProgramStore {
public:
    using Result = idisplay::iPrograms::Result;   // Ok, NotFound, Busy, NoSpace, BadName, Failed

    virtual ~iProgramStore() = default;

    // The i-th program (any order, stable while nothing changes).
    virtual bool entry(uint16_t i, idisplay::xProgramInfo& out) = 0;

    virtual Result openRead(const char* name, uint32_t& bytes) = 0;
    // Up to cap bytes: how many, 0 at the end, negative when the store fails.
    virtual int read(uint8_t* buf, size_t cap) = 0;
    virtual void closeRead() = 0;

    // A new program, bytes long, replacing any of that name only at
    // commit(), whole (a power cut leaves the old one or the new one).
    virtual Result beginWrite(const char* name, uint32_t bytes) = 0;
    virtual Result write(const uint8_t* data, size_t n) = 0;
    virtual Result commit() = 0;      // Failed unless exactly bytes were written
    virtual void abortWrite() = 0;

    virtual Result remove(const char* name) = 0;
};

}  // namespace upy
