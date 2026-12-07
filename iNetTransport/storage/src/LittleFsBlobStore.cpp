#include "LittleFsBlobStore.h"
#include <cstring>

LittleFsBlobStore::LittleFsBlobStore(LittleFsNor& fs, const char* path) : fs_(fs) {
    const size_t n = path ? std::strlen(path) : 0;
    if (n < 2 || path[0] != '/' || path[n - 1] == '/' || n + 4 > kMaxPath) return;
    std::memcpy(path_, path, n + 1);
    std::memcpy(tmp_, path, n);
    std::memcpy(tmp_ + n, ".tmp", 5);
    pathOk_ = true;
}

// Under the lock.
bool LittleFsBlobStore::openFile(lfs_file_t* f, const char* path, int flags) {
    std::memset(&fileCfg_, 0, sizeof fileCfg_);
    fileCfg_.buffer = fileBuf_;   // LFS_NO_MALLOC: the open file brings its own cache
    error_ = lfs_file_opencfg(fs_.lfs(), f, path, flags, &fileCfg_);
    return error_ == 0;
}

// Every folder above path_, each made if missing. Under the lock.
bool LittleFsBlobStore::makeParent() {
    char dir[kMaxPath + 1];
    for (size_t i = 1; path_[i] != 0; ++i) {
        if (path_[i] != '/') continue;
        std::memcpy(dir, path_, i);
        dir[i] = 0;
        const int err = lfs_mkdir(fs_.lfs(), dir);
        if (err != 0 && err != LFS_ERR_EXIST) {
            error_ = err;
            return false;
        }
    }
    return true;
}

iBlobStore::Load LittleFsBlobStore::load(uint8_t* buf, size_t cap, size_t& len) {
    len = 0;
    if (!pathOk_ || !fs_.mounted()) return Load::Failed;
    iLockGuard g(fs_.lock());
    lfs_file_t f;
    if (!openFile(&f, path_, LFS_O_RDONLY)) {
        if (error_ == LFS_ERR_NOENT) {
            error_ = 0;
            return Load::Missing;
        }
        return Load::Failed;
    }
    const lfs_soff_t size = lfs_file_size(fs_.lfs(), &f);
    bool ok = size >= 0 && static_cast<size_t>(size) <= cap && (size == 0 || buf != nullptr);
    if (ok && size > 0) {
        const lfs_ssize_t got = lfs_file_read(fs_.lfs(), &f, buf, static_cast<lfs_size_t>(size));
        ok = got == size;
        if (got < 0) error_ = got;
    }
    const int err = lfs_file_close(fs_.lfs(), &f);
    if (err != 0) error_ = err;
    if (!ok || err != 0) return Load::Failed;
    len = static_cast<size_t>(size);
    return Load::Ok;
}

bool LittleFsBlobStore::save(const uint8_t* buf, size_t len) {
    if (!pathOk_ || !fs_.mounted() || (buf == nullptr && len != 0)) return false;
    iLockGuard g(fs_.lock());
    if (!makeParent()) return false;
    lfs_file_t f;
    if (!openFile(&f, tmp_, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC)) return false;
    bool ok = true;
    if (len > 0) {
        const lfs_ssize_t put = lfs_file_write(fs_.lfs(), &f, buf, static_cast<lfs_size_t>(len));
        ok = put == static_cast<lfs_ssize_t>(len);
        if (put < 0) error_ = put;
    }
    // The data reaches the flash here. After a failed write LittleFS (v2.9,
    // LFS_F_ERRED) commits nothing, so the old file is untouched either way.
    const int err = lfs_file_close(fs_.lfs(), &f);
    if (err != 0) error_ = err;
    if (!ok || err != 0) {
        lfs_remove(fs_.lfs(), tmp_);   // best effort: the next save truncates it anyway
        return false;
    }
    const int rn = lfs_rename(fs_.lfs(), tmp_, path_);   // replaces path_ in one commit
    if (rn != 0) {
        error_ = rn;
        return false;
    }
    error_ = 0;
    return true;
}

bool LittleFsBlobStore::erase() {
    if (!pathOk_ || !fs_.mounted()) return false;
    iLockGuard g(fs_.lock());
    const int a = lfs_remove(fs_.lfs(), path_);
    const int b = lfs_remove(fs_.lfs(), tmp_);
    const bool ok = (a == 0 || a == LFS_ERR_NOENT) && (b == 0 || b == LFS_ERR_NOENT);
    error_ = ok ? 0 : (a != 0 && a != LFS_ERR_NOENT ? a : b);
    return ok;
}
