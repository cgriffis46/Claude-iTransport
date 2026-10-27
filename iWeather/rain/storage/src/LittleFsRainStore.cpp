#include "LittleFsRainStore.h"
#include <string.h>

namespace rain {

// The folder a path is in ("rain" for "rain/2026-10.bin"), made if missing.
bool LittleFsRainStore::makeParent(const char* path) {
	const char* slash = strrchr(path, '/');
	if (!slash || slash == path) return true;
	char dir[48];
	const size_t n = (size_t)(slash - path);
	if (n >= sizeof dir) return false;
	memcpy(dir, path, n);
	dir[n] = 0;
	const int e = lfs_mkdir(_fs.lfs(), dir);
	return e == 0 || e == LFS_ERR_EXIST;
}

bool LittleFsRainStore::closeLocked() {
	if (!_open) return true;
	_open = false;
	return lfs_file_close(_fs.lfs(), &_log) == 0;
}

bool LittleFsRainStore::open(const char* path, bool create) {
	iLockGuard g(_fs.lock());
	closeLocked();
	if (!_fs.mounted()) return false;
	if (create && !makeParent(path)) return false;
	memset(&_logCfg, 0, sizeof _logCfg);
	_logCfg.buffer = _logBuf;
	const int flags = LFS_O_RDWR | LFS_O_APPEND | (create ? LFS_O_CREAT : 0);
	if (lfs_file_opencfg(_fs.lfs(), &_log, path, flags, &_logCfg) != 0) return false;
	_open = true;
	return true;
}

bool LittleFsRainStore::close() {
	iLockGuard g(_fs.lock());
	return closeLocked();
}

int32_t LittleFsRainStore::size() {
	iLockGuard g(_fs.lock());
	if (!_open) return -1;
	const lfs_soff_t n = lfs_file_size(_fs.lfs(), &_log);
	return n < 0 ? -1 : (int32_t)n;
}

bool LittleFsRainStore::read(uint32_t offset, void* buf, size_t len) {
	iLockGuard g(_fs.lock());
	if (!_open) return false;
	if (lfs_file_seek(_fs.lfs(), &_log, (lfs_soff_t)offset, LFS_SEEK_SET) < 0) return false;
	return lfs_file_read(_fs.lfs(), &_log, buf, (lfs_size_t)len) == (lfs_ssize_t)len;
}

bool LittleFsRainStore::append(const void* data, size_t len) {
	iLockGuard g(_fs.lock());
	if (!_open) return false;
	return lfs_file_write(_fs.lfs(), &_log, data, (lfs_size_t)len) == (lfs_ssize_t)len;   // O_APPEND: at the end
}

bool LittleFsRainStore::sync() {
	iLockGuard g(_fs.lock());
	return _open && lfs_file_sync(_fs.lfs(), &_log) == 0;
}

bool LittleFsRainStore::save(const char* path, const void* data, size_t len) {
	iLockGuard g(_fs.lock());
	if (!_fs.mounted() || !makeParent(path)) return false;
	memset(&_smallCfg, 0, sizeof _smallCfg);
	_smallCfg.buffer = _smallBuf;
	if (lfs_file_opencfg(_fs.lfs(), &_small, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &_smallCfg) != 0)
		return false;
	const bool wrote = lfs_file_write(_fs.lfs(), &_small, data, (lfs_size_t)len) == (lfs_ssize_t)len;
	const bool closed = lfs_file_close(_fs.lfs(), &_small) == 0;
	return wrote && closed;
}

int32_t LittleFsRainStore::load(const char* path, void* buf, size_t cap) {
	iLockGuard g(_fs.lock());
	if (!_fs.mounted()) return -1;
	memset(&_smallCfg, 0, sizeof _smallCfg);
	_smallCfg.buffer = _smallBuf;
	if (lfs_file_opencfg(_fs.lfs(), &_small, path, LFS_O_RDONLY, &_smallCfg) != 0) return -1;
	const lfs_ssize_t n = lfs_file_read(_fs.lfs(), &_small, buf, (lfs_size_t)cap);
	lfs_file_close(_fs.lfs(), &_small);
	return n < 0 ? -1 : (int32_t)n;
}

} // namespace rain
