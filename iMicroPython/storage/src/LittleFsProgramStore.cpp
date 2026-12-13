#include "LittleFsProgramStore.h"
#include <string.h>
#include "iLock.h"

namespace upy {

using PR = idisplay::iPrograms::Result;

LittleFsProgramStore::LittleFsProgramStore(LittleFsNor& fs, const Config& c) : fs_(fs), cfg_(c) {
    strncpy(dir_, c.dir != nullptr ? c.dir : "/prog", kMaxDir);
    dir_[kMaxDir] = 0;
    memset(&rcfg_, 0, sizeof rcfg_);
    rcfg_.buffer = rbuf_;
    memset(&wcfg_, 0, sizeof wcfg_);
    wcfg_.buffer = wbuf_;
}

void LittleFsProgramStore::path(char* out, const char* name, const char* ext) const {
    out[0] = 0;
    strncat(out, dir_, kPath - 1);
    strncat(out, "/", kPath - 1 - strlen(out));
    strncat(out, name, kPath - 1 - strlen(out));
    strncat(out, ext, kPath - 1 - strlen(out));
}

PR LittleFsProgramStore::fail(int e) {
    err_ = e;
    if (e == LFS_ERR_NOENT) return PR::NotFound;
    if (e == LFS_ERR_NOSPC || e == LFS_ERR_FBIG) return PR::NoSpace;
    return PR::Failed;
}

bool LittleFsProgramStore::entry(uint16_t i, idisplay::xProgramInfo& out) {
    iLockGuard g(fs_.lock());
    lfs_dir_t d;
    if (lfs_dir_open(fs_.lfs(), &d, dir_) < 0) return false;
    struct lfs_info info;
    uint16_t seen = 0;
    bool found = false;
    while (!found && lfs_dir_read(fs_.lfs(), &d, &info) > 0) {
        if (info.type != LFS_TYPE_REG) continue;
        const size_t n = strlen(info.name);
        if (n < 5 || strcmp(info.name + n - 4, ".mpy") != 0) continue;
        if (n - 4 > idisplay::xProgramInfo::kMaxName) continue;
        char name[idisplay::xProgramInfo::kMaxName + 1];
        memcpy(name, info.name, n - 4);
        name[n - 4] = 0;
        if (!idisplay::iPrograms::validName(name)) continue;
        if (seen++ != i) continue;
        strcpy(out.name, name);
        out.bytes = info.size;
        found = true;
    }
    lfs_dir_close(fs_.lfs(), &d);
    return found;
}

PR LittleFsProgramStore::openRead(const char* name, uint32_t& bytes) {
    if (!idisplay::iPrograms::validName(name)) return PR::BadName;
    iLockGuard g(fs_.lock());
    if (reading_) return PR::Busy;
    char p[kPath];
    path(p, name, ".mpy");
    const int e = lfs_file_opencfg(fs_.lfs(), &rfile_, p, LFS_O_RDONLY, &rcfg_);
    if (e < 0) return fail(e);
    const lfs_soff_t size = lfs_file_size(fs_.lfs(), &rfile_);
    if (size < 0) { lfs_file_close(fs_.lfs(), &rfile_); return fail(int(size)); }
    reading_ = true;
    strcpy(readName_, name);
    bytes = uint32_t(size);
    return PR::Ok;
}

int LittleFsProgramStore::read(uint8_t* buf, size_t cap) {
    iLockGuard g(fs_.lock());
    if (!reading_) return -1;
    const lfs_ssize_t n = lfs_file_read(fs_.lfs(), &rfile_, buf, lfs_size_t(cap));
    if (n < 0) err_ = int(n);
    return int(n);
}

void LittleFsProgramStore::closeRead() {
    iLockGuard g(fs_.lock());
    if (!reading_) return;
    lfs_file_close(fs_.lfs(), &rfile_);
    reading_ = false;
    readName_[0] = 0;
}

void LittleFsProgramStore::dropWrite() {
    if (!writing_) return;
    lfs_file_close(fs_.lfs(), &wfile_);
    char p[kPath];
    path(p, writeName_, ".part");
    lfs_remove(fs_.lfs(), p);
    writing_ = false;
}

PR LittleFsProgramStore::beginWrite(const char* name, uint32_t bytes) {
    if (!idisplay::iPrograms::validName(name)) return PR::BadName;
    if (bytes > cfg_.maxBytes) return PR::NoSpace;
    iLockGuard g(fs_.lock());
    if (writing_) dropWrite();
    const int m = lfs_mkdir(fs_.lfs(), dir_);
    if (m < 0 && m != LFS_ERR_EXIST) return fail(m);
    char p[kPath];
    path(p, name, ".part");
    lfs_remove(fs_.lfs(), p);               // one left by a power cut
    const int e = lfs_file_opencfg(fs_.lfs(), &wfile_, p, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &wcfg_);
    if (e < 0) return fail(e);
    writing_ = true;
    strcpy(writeName_, name);
    writeBytes_ = bytes;
    written_ = 0;
    return PR::Ok;
}

PR LittleFsProgramStore::write(const uint8_t* data, size_t n) {
    iLockGuard g(fs_.lock());
    if (!writing_) return PR::Failed;
    if (written_ + n > writeBytes_) { dropWrite(); return PR::Failed; }
    const lfs_ssize_t w = lfs_file_write(fs_.lfs(), &wfile_, data, lfs_size_t(n));
    if (w < 0 || size_t(w) != n) {
        const PR r = fail(w < 0 ? int(w) : LFS_ERR_IO);
        dropWrite();
        return r;
    }
    written_ += uint32_t(n);
    return PR::Ok;
}

PR LittleFsProgramStore::commit() {
    iLockGuard g(fs_.lock());
    if (!writing_) return PR::Failed;
    if (written_ != writeBytes_) { dropWrite(); return PR::Failed; }
    if (reading_ && strcmp(readName_, writeName_) == 0) { dropWrite(); return PR::Busy; }
    const int c = lfs_file_close(fs_.lfs(), &wfile_);   // LittleFS commits the file here
    writing_ = false;
    char part[kPath], mpy[kPath];
    path(part, writeName_, ".part");
    path(mpy, writeName_, ".mpy");
    if (c < 0) { lfs_remove(fs_.lfs(), part); return fail(c); }
    const int r = lfs_rename(fs_.lfs(), part, mpy);
    if (r < 0) { lfs_remove(fs_.lfs(), part); return fail(r); }
    return PR::Ok;
}

void LittleFsProgramStore::abortWrite() {
    iLockGuard g(fs_.lock());
    dropWrite();
}

PR LittleFsProgramStore::remove(const char* name) {
    if (!idisplay::iPrograms::validName(name)) return PR::BadName;
    iLockGuard g(fs_.lock());
    if (reading_ && strcmp(readName_, name) == 0) return PR::Busy;
    char p[kPath];
    path(p, name, ".mpy");
    const int e = lfs_remove(fs_.lfs(), p);
    return e < 0 ? fail(e) : PR::Ok;
}

}  // namespace upy
