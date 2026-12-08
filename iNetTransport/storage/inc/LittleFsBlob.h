#pragma once
#include <cstddef>
#include <cstdint>
#include "LittleFsNor.h"

// One small file on LittleFS, saved and loaded whole: settings, the user
// table. Blocking, under LittleFsNor's lock; one call at a time per object.
//
// The file is a 12 byte header (magic "BLOB", the length, CRC-32 of the
// data, zlib's), then the data. save() writes <path>.new whole, closes it
// (LittleFS commits on close), then renames it over <path>, which LittleFS
// does atomically (its README): a power cut leaves the old file or the
// new one, never a mix. A stray .new from a cut is removed by the next
// save() or erase(), and load() never looks at it.
//
// load(): Missing only when no file is there (the one case a caller may
// treat as "nothing stored yet"); a file that is there but can't be read,
// is the wrong length, too long for cap or fails its CRC is Failed.
//
// The file buffer (kFileBuf, LittleFS's per-file cache) is wiped after
// each call; LittleFsNor's own read and program caches are not (LittleFS
// owns them), so a copy of the last bytes read or written can stay there
// until something else passes through. The data is in the flash in the
// clear anyway.
class LittleFsBlob {
public:
    enum class Load : uint8_t { Ok, Missing, Failed };
    static constexpr size_t kHeader = 12;
    static constexpr size_t kMaxPath = 63;

    // path: absolute, at most kMaxPath characters (".new" is added); its
    // folders are made on save. The LittleFsNor outlives this object.
    LittleFsBlob(LittleFsNor& fs, const char* path);

    Load load(uint8_t* buf, size_t cap, size_t& len);
    bool save(const uint8_t* data, size_t len);
    bool erase();   // true when no file is left (none there counts)

    static uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0);

private:
    bool makeParents(const char* path);
    void wipe();

    LittleFsNor& fs_;
    char path_[kMaxPath + 1];
    char tmp_[kMaxPath + 5];
    lfs_file_t file_;
    struct lfs_file_config cfg_;
    alignas(4) uint8_t buf_[LittleFsNor::kCacheBytes];
};
