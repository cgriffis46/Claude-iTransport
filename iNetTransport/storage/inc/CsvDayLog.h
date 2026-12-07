#pragma once
#include <cstddef>
#include <cstdint>
#include "iLogStore.h"

// A data log in CSV files, one a day, kept in an iLogStore (LittleFS
// through HttpLittleFsFiles, so the web server serves them):
//
//     <dir>/20261207.csv            the records of a day (UTC, or UTC +
//                                   dayOffsetS), once the time is known
//     <dir>/b00042.csv              the records of start 42 made before it was
//
//     utc,boot,uptime_s,t_c,rh_pct,p_hpa          (the header, once a file)
//     2026-12-07T12:34:00Z,42,3600,21.5,40.2,1013.25
//     ,42,60,21.4,40.0,                           (no time yet; NAN is empty)
//
// Records wait in RAM and are written together (flushRecords of them, or
// the oldest flushMs old, or requestFlush()), one append a file: fewer
// flash writes, and a power cut loses at most what was waiting. An append
// to a file being downloaded waits (retryMs); records that don't fit while
// they wait are dropped and counted (the newest: add() returns false).
// When the store's free space falls under minFreeBytes the oldest files go:
// other starts' undated files first, then the oldest days; never the file
// being written. Free space is looked at every spaceCheckMs (LittleFS's is a
// walk over the whole file system, under its lock) and when an append finds
// the store full.
//
// One thread: add(), poll() and the rest are not thread safe. The storage
// is the derived class's (CsvDayLogBuffers below); nothing is allocated.
class CsvDayLog {
public:
    struct Column {
        const char* name;       // letters, digits, '_', '.', '-'
        uint8_t     decimals;   // 0..6
    };
    struct Config {
        const char*   dir = "/log";
        const Column* columns = nullptr;
        uint8_t       columnCount = 0;
        uint16_t      boot = 0;                 // this start's number (flash.cpp's boot count)
        int32_t       dayOffsetS = 0;           // the files' days: UTC + this (a fixed offset, no DST)
        uint16_t      flushRecords = 10;        // write when this many wait...
        uint32_t      flushMs = 600000;         // ...or the oldest has waited this long
        uint32_t      retryMs = 5000;           // after Busy, NoSpace or Failed
        uint32_t      minFreeBytes = 256 * 1024;
        uint32_t      spaceCheckMs = 3600000;   // under 2^31
        uint8_t       maxDeletes = 8;           // files removed per check at most
    };
    struct Stats {
        uint32_t added = 0;        // records taken
        uint32_t dropped = 0;      // records refused: no room while waiting
        uint32_t written = 0;      // records on the storage
        uint32_t appends = 0;      // appends that succeeded
        uint32_t busy = 0;         // appends refused: the file was being read
        uint32_t failures = 0;     // appends that failed (full included)
        uint32_t full = 0;         // ...of them: no space
        uint32_t deleted = 0;      // old files removed
        uint32_t deleteFailures = 0;
        uint32_t spaceChecks = 0;
        uint64_t freeBytes = 0;    // at the last check (0: none yet)
    };

    // Checks the configuration (names, decimals, no more columns than the
    // buffers hold, the header and one record fitting the text buffer).
    // false: nothing will be logged.
    bool begin(uint32_t nowMs);
    bool ready() const { return ready_; }

    // One record: utc 0 if the time isn't known; columnCount values (NAN
    // or infinite: an empty field; magnitudes of 1e15 and over too).
    bool add(uint32_t nowMs, uint32_t utc, const float* values);
    // Writes what is due, removes old files when space is low. Call it
    // often (each add() and every few seconds).
    void poll(uint32_t nowMs);
    // The waiting records go at the next poll(), due or not.
    void requestFlush() { flushAsked_ = true; }

    size_t waiting() const { return count_; }
    const Stats& stats() const { return stats_; }
    // The file the last append went to ("" before one), e.g. "/log/20261207.csv".
    const char* lastFile() const { return lastFile_; }

    // A file's name for a record: "20261207.csv", or "b00042.csv" when utc
    // is 0. out holds 13 bytes.
    static void fileName(uint32_t utc, int32_t dayOffsetS, uint16_t boot, char* out);
    // value with decimals (rounded half away from zero, no "-0"); "" for
    // NAN, infinities and |value| x 10^decimals >= 1e15. Returns its length;
    // out holds 24 bytes.
    static size_t formatNumber(float value, uint8_t decimals, char* out);
    // "2026-12-07T12:34:56Z" (20 characters and a NUL).
    static void formatUtc(uint32_t utc, char* out);

protected:
    struct Slot {
        uint32_t utc;
        uint32_t upS;
        uint32_t addMs;
    };
    CsvDayLog(iLogStore& store, const Config& cfg, Slot* slots, float* values, size_t capacity, size_t columns,
              char* text, size_t textCap);
    ~CsvDayLog() = default;

private:
    static constexpr size_t kMaxPath = 64;
    size_t lineLength(size_t i, char* out) const;   // record i (0 oldest) as a line into out
    bool   writeSome(uint32_t nowMs);
    void   checkSpace(uint32_t nowMs);
    void   path(const char* name, char* out) const;
    uint32_t upS(uint32_t nowMs);

    iLogStore& store_;
    Config     cfg_;
    Slot*      slots_;
    float*     values_;
    size_t     cap_;
    size_t     colCap_;
    char*      text_;
    size_t     textCap_;
    size_t     headerLen_ = 0;   // the header at text_[0..headerLen_), NUL-ended
    size_t     maxLine_ = 0;     // the longest a record's line can be
    size_t     head_ = 0, count_ = 0;
    bool       ready_ = false, flushAsked_ = false, checkNow_ = true;
    bool       holdOff_ = false;
    uint32_t   holdStart_ = 0, nextCheck_ = 0;
    uint32_t   lastNow_ = 0;
    uint64_t   upMs_ = 0;
    bool       started_ = false;
    char       lastFile_[kMaxPath] = {};
    char       pending_[13] = {};   // the file the oldest waiting record goes to
    Stats      stats_;
};

// The storage: RECORDS waiting records of COLUMNS values each, and a text
// buffer of TEXT bytes for the header and the lines of one append.
template <size_t RECORDS, size_t COLUMNS, size_t TEXT = 2048>
class CsvDayLogBuffers : public CsvDayLog {
public:
    static_assert(RECORDS > 0 && COLUMNS > 0, "room for a record");
    CsvDayLogBuffers(iLogStore& store, const Config& cfg)
        : CsvDayLog(store, cfg, slots_, values_, RECORDS, COLUMNS, text_, TEXT) {}

private:
    Slot  slots_[RECORDS];
    float values_[RECORDS * COLUMNS];
    char  text_[TEXT];
};
