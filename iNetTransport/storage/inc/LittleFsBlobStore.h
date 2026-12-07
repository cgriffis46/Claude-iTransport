#pragma once
#include <cstddef>
#include <cstdint>
#include "LittleFsNor.h"
#include "iBlobStore.h"

// An iBlobStore as one file on LittleFS:
//
//     static LittleFsBlobStore retainStore(fs, "/plc/retain.bin");
//
// save() writes "<path>.tmp" (made new, then closed: LittleFS commits it
// there), then renames it over path. LittleFS's rename is one metadata
// commit, so a power cut leaves the old file or the new one (LittleFS's
// own guarantee, and tested here with a cut at every flash operation of a
// save). A ".tmp" left by a cut is just overwritten by the next save, and
// removed by erase().
//
// The folder is made if needed. Every call holds the file system's lock
// (LittleFsNor::lock()) for its whole length; this class's own file buffer
// is used only under it. load() of a file longer than cap is Failed.
//
// Wear: a blob of a few hundred bytes is small enough for LittleFS to keep
// inline in its folder's metadata, so a save is a few metadata commits
// (tens of bytes programmed each) and an erase only when a metadata block
// fills and is compacted; LittleFS moves a metadata pair to new blocks
// after Config::blockCycles (500) erases. plc_retain_store_test counts the
// erases per save on the simulated MX25R6435F.
class LittleFsBlobStore : public iBlobStore {
public:
    static constexpr size_t kMaxPath = 63;

    // path: absolute, at most kMaxPath - 4 characters (".tmp" is added).
    // fs must outlive this.
    LittleFsBlobStore(LittleFsNor& fs, const char* path);

    Load load(uint8_t* buf, size_t cap, size_t& len) override;
    bool save(const uint8_t* buf, size_t len) override;
    bool erase() override;

    int lastError() const { return error_; }   // the last lfs_error (0: none)
    bool pathOk() const { return pathOk_; }

private:
    bool openFile(lfs_file_t* f, const char* path, int flags);
    bool makeParent();

    LittleFsNor& fs_;
    char         path_[kMaxPath + 1] = {};
    char         tmp_[kMaxPath + 1] = {};
    bool         pathOk_ = false;
    int          error_ = 0;
    struct lfs_file_config fileCfg_ = {};
    alignas(4) uint8_t fileBuf_[LittleFsNor::kCacheBytes];
};
