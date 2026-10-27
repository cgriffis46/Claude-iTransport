/*
 * iRainStore.h
 *
 *  Where the rain log lives: a file system seen as one open file at a
 *  time, plus small files written whole. LittleFsRainStore (storage/) is
 *  LittleFS on SPI NOR; RamRainStore (test/) keeps files in memory.
 *
 *  One user at a time: RainLogWriter and RainLogReader share a store
 *  from the same thread (the logger task), never two threads at once.
 *  The store itself takes whatever lock its file system needs per call.
 */

#ifndef I_RAIN_STORE_H_
#define I_RAIN_STORE_H_

#include <stddef.h>
#include <stdint.h>

namespace rain {

class iRainStore {
public:
	virtual ~iRainStore() {}

	// Opens path to read and append; with create, makes it (and its
	// folder) if missing. Any file already open is closed first.
	virtual bool open(const char* path, bool create) = 0;
	// Closes it, committing what was appended (as sync()).
	virtual bool close() = 0;
	virtual int32_t size() = 0;                                    // bytes, -1 on error
	virtual bool read(uint32_t offset, void* buf, size_t len) = 0; // all of it or false
	virtual bool append(const void* data, size_t len) = 0;         // at the end, all or false
	// What was appended survives a power cut from here on.
	virtual bool sync() = 0;

	// A small file replaced whole: after a power cut it is either the old
	// contents or the new.
	virtual bool save(const char* path, const void* data, size_t len) = 0;
	// Its contents; the length, or -1 if missing or unreadable.
	virtual int32_t load(const char* path, void* buf, size_t cap) = 0;
};

} // namespace rain

#endif /* I_RAIN_STORE_H_ */
