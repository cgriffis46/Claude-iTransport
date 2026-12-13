// upy::LittleFsProgramStore: user programs as files on LittleFS
// (iNetTransport's LittleFsNor): <dir>/<name>.mpy.
//
// An upload is written to <dir>/<name>.part and renamed over <name>.mpy at
// commit(), which LittleFS does atomically: a power cut leaves the old
// program or the new one. A .part left by a cut is removed by the next
// upload of that name (and never listed or run). Every call holds
// LittleFsNor's lock for its own length only.
//
// The file being read (a program loading) can't be replaced or removed
// (Busy): LittleFS's allocator doesn't protect the blocks of a file that is
// only open for reading. Two file caches (LittleFsNor::kCacheBytes each),
// one for the reader and one for the writer; about 700 bytes in all.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "LittleFsNor.h"
#include "iProgramStore.h"

namespace upy {

class LittleFsProgramStore : public iProgramStore {
public:
    static constexpr size_t kMaxDir = 23;

    struct Config {
        const char* dir = "/prog";          // absolute, at most kMaxDir characters; made when needed
        uint32_t maxBytes = 64u * 1024u;    // the largest program taken
    };

    // The LittleFsNor outlives this object and is mounted before use.
    LittleFsProgramStore(LittleFsNor& fs, const Config& c);

    bool entry(uint16_t i, idisplay::xProgramInfo& out) override;
    Result openRead(const char* name, uint32_t& bytes) override;
    int read(uint8_t* buf, size_t cap) override;
    void closeRead() override;
    Result beginWrite(const char* name, uint32_t bytes) override;
    Result write(const uint8_t* data, size_t n) override;
    Result commit() override;
    void abortWrite() override;
    Result remove(const char* name) override;

    int lastError() const { return err_; }   // the last lfs error seen (0 none)

private:
    static constexpr size_t kPath = kMaxDir + 1 + idisplay::xProgramInfo::kMaxName + 5 + 1;
    void path(char* out, const char* name, const char* ext) const;
    Result fail(int e);
    void dropWrite();                        // under the lock

    LittleFsNor& fs_;
    Config cfg_;
    char dir_[kMaxDir + 1];
    int err_ = 0;

    lfs_file_t rfile_;
    struct lfs_file_config rcfg_;
    bool reading_ = false;
    char readName_[idisplay::xProgramInfo::kMaxName + 1] = {};
    alignas(4) uint8_t rbuf_[LittleFsNor::kCacheBytes];

    lfs_file_t wfile_;
    struct lfs_file_config wcfg_;
    bool writing_ = false;
    char writeName_[idisplay::xProgramInfo::kMaxName + 1] = {};
    uint32_t writeBytes_ = 0;
    uint32_t written_ = 0;
    alignas(4) uint8_t wbuf_[LittleFsNor::kCacheBytes];
};

}  // namespace upy
