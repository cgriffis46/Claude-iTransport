/*
 * LittleFsRainStore.h
 *
 *  The rain log on LittleFS (iNetTransport's LittleFsNor, on a SPI NOR
 *  chip): one file open for the log, another for the small files saved
 *  whole, each with its own cache buffer (LFS_NO_MALLOC). Every call
 *  takes the file system's lock, so the web server can share the chip.
 *
 *  LittleFS makes what is appended part of the file only at sync or
 *  close, and a file rewritten whole (save()) is the old one until its
 *  close: after a power cut either is as it was, or as written.
 */

#ifndef LITTLE_FS_RAIN_STORE_H_
#define LITTLE_FS_RAIN_STORE_H_

#include "iRainStore.h"
#include "LittleFsNor.h"

namespace rain {

class LittleFsRainStore : public iRainStore {
public:
	explicit LittleFsRainStore(LittleFsNor& fs) : _fs(fs) {}

	bool open(const char* path, bool create) override;
	bool close() override;
	int32_t size() override;
	bool read(uint32_t offset, void* buf, size_t len) override;
	bool append(const void* data, size_t len) override;
	bool sync() override;
	bool save(const char* path, const void* data, size_t len) override;
	int32_t load(const char* path, void* buf, size_t cap) override;

private:
	bool makeParent(const char* path);
	bool closeLocked();

	LittleFsNor& _fs;
	lfs_file_t _log;
	struct lfs_file_config _logCfg;
	bool _open = false;
	lfs_file_t _small;
	struct lfs_file_config _smallCfg;
	alignas(4) uint8_t _logBuf[LittleFsNor::kCacheBytes];
	alignas(4) uint8_t _smallBuf[LittleFsNor::kCacheBytes];
};

} // namespace rain

#endif /* LITTLE_FS_RAIN_STORE_H_ */
