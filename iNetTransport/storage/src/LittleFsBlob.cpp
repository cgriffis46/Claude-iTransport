#include "LittleFsBlob.h"
#include <cstring>

namespace {
const uint8_t kMagic[4] = {'B', 'L', 'O', 'B'};

void put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24);
}
uint32_t get32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}
}  // namespace

LittleFsBlob::LittleFsBlob(LittleFsNor& fs, const char* path) : fs_(fs), file_(), cfg_() {
    path_[0] = 0;
    tmp_[0] = 0;
    if (path != nullptr && path[0] == '/' && std::strlen(path) <= kMaxPath) {
        std::strcpy(path_, path);
        std::strcpy(tmp_, path);
        std::strcat(tmp_, ".new");
    }
}

// zlib's CRC-32 (reflected 0xEDB88320), bit by bit: small and rarely run.
uint32_t LittleFsBlob::crc32(const uint8_t* p, size_t n, uint32_t crc) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void LittleFsBlob::wipe() {
    volatile uint8_t* p = buf_;
    for (size_t i = 0; i < sizeof buf_; ++i) p[i] = 0;
}

bool LittleFsBlob::makeParents(const char* path) {
    char dir[kMaxPath + 1];
    std::strcpy(dir, path);
    for (char* s = dir + 1; *s; ++s) {
        if (*s != '/') continue;
        *s = 0;
        const int e = lfs_mkdir(fs_.lfs(), dir);
        *s = '/';
        if (e != 0 && e != LFS_ERR_EXIST) return false;
    }
    return true;
}

LittleFsBlob::Load LittleFsBlob::load(uint8_t* buf, size_t cap, size_t& len) {
    len = 0;
    if (path_[0] == 0) return Load::Failed;
    iLockGuard g(fs_.lock());
    if (!fs_.mounted()) return Load::Failed;
    std::memset(&cfg_, 0, sizeof cfg_);
    cfg_.buffer = buf_;
    const int e = lfs_file_opencfg(fs_.lfs(), &file_, path_, LFS_O_RDONLY, &cfg_);
    if (e == LFS_ERR_NOENT) { wipe(); return Load::Missing; }
    if (e != 0) { wipe(); return Load::Failed; }
    Load res = Load::Failed;
    uint8_t h[kHeader];
    const lfs_soff_t size = lfs_file_size(fs_.lfs(), &file_);
    if (lfs_file_read(fs_.lfs(), &file_, h, kHeader) == static_cast<lfs_ssize_t>(kHeader) &&
        std::memcmp(h, kMagic, 4) == 0) {
        const uint32_t n = get32(h + 4);
        if (size >= 0 && static_cast<uint64_t>(size) == kHeader + static_cast<uint64_t>(n) && n <= cap &&
            (n == 0 || buf != nullptr) &&
            lfs_file_read(fs_.lfs(), &file_, buf, n) == static_cast<lfs_ssize_t>(n)) {
            if (crc32(buf, n) == get32(h + 8)) {
                len = n;
                res = Load::Ok;
            } else if (n) {
                std::memset(buf, 0, n);   // nothing half-trusted left behind
            }
        }
    }
    lfs_file_close(fs_.lfs(), &file_);
    wipe();
    return res;
}

bool LittleFsBlob::save(const uint8_t* data, size_t len) {
    if (path_[0] == 0 || (len && data == nullptr) || len > 0x7FFFFFF0u) return false;
    iLockGuard g(fs_.lock());
    if (!fs_.mounted() || !makeParents(path_)) return false;
    lfs_remove(fs_.lfs(), tmp_);   // a stray one from a cut
    std::memset(&cfg_, 0, sizeof cfg_);
    cfg_.buffer = buf_;
    if (lfs_file_opencfg(fs_.lfs(), &file_, tmp_, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &cfg_) != 0) {
        wipe();
        return false;
    }
    uint8_t h[kHeader];
    std::memcpy(h, kMagic, 4);
    put32(h + 4, static_cast<uint32_t>(len));
    put32(h + 8, crc32(data, len));
    bool ok = lfs_file_write(fs_.lfs(), &file_, h, kHeader) == static_cast<lfs_ssize_t>(kHeader) &&
              (len == 0 || lfs_file_write(fs_.lfs(), &file_, data, static_cast<lfs_size_t>(len)) ==
                               static_cast<lfs_ssize_t>(len));
    ok = (lfs_file_close(fs_.lfs(), &file_) == 0) && ok;
    wipe();
    if (ok) ok = lfs_rename(fs_.lfs(), tmp_, path_) == 0;
    if (!ok) lfs_remove(fs_.lfs(), tmp_);
    return ok;
}

bool LittleFsBlob::erase() {
    if (path_[0] == 0) return false;
    iLockGuard g(fs_.lock());
    if (!fs_.mounted()) return false;
    lfs_remove(fs_.lfs(), tmp_);
    const int e = lfs_remove(fs_.lfs(), path_);
    return e == 0 || e == LFS_ERR_NOENT;
}
