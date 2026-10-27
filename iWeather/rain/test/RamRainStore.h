// An iRainStore in memory for the host tests: files as byte vectors,
// appends visible only after sync() or close() (as LittleFS does), and
// faults on request: fail the Nth call of a kind, or every one.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "iRainStore.h"

class RamRainStore : public rain::iRainStore {
public:
	std::map<std::string, std::vector<uint8_t>> files;   // committed contents
	// Faults: a call of that kind fails while its counter is 0 (counting
	// down from n before it), or always with failAll*.
	int failOpenIn = -1, failAppendIn = -1, failSyncIn = -1, failSaveIn = -1;
	bool failAllAppends = false, failAllSaves = false;
	int opens = 0, appends = 0, syncs = 0, saves = 0, maxOpen = 0, nowOpen = 0;

	bool open(const char* path, bool create) override {
		close();
		++opens;
		if (hit(failOpenIn)) return false;
		auto it = files.find(path);
		if (it == files.end()) {
			if (!create) return false;
			files[path];
		}
		path_ = path;
		pending_ = files[path_];
		open_ = true;
		++nowOpen;
		if (nowOpen > maxOpen) maxOpen = nowOpen;
		return true;
	}
	bool close() override {
		if (!open_) return true;
		files[path_] = pending_;
		open_ = false;
		--nowOpen;
		return true;
	}
	int32_t size() override { return open_ ? (int32_t)pending_.size() : -1; }
	bool read(uint32_t off, void* buf, size_t len) override {
		if (!open_ || off + len > pending_.size()) return false;
		std::memcpy(buf, pending_.data() + off, len);
		return true;
	}
	bool append(const void* data, size_t len) override {
		++appends;
		if (!open_ || failAllAppends || hit(failAppendIn)) return false;
		const uint8_t* p = static_cast<const uint8_t*>(data);
		pending_.insert(pending_.end(), p, p + len);
		return true;
	}
	bool sync() override {
		++syncs;
		if (!open_ || hit(failSyncIn)) {
			// A failed sync: nothing appended since the last one survives.
			if (open_) pending_ = files[path_];
			return false;
		}
		files[path_] = pending_;
		return true;
	}
	bool save(const char* path, const void* data, size_t len) override {
		++saves;
		if (failAllSaves || hit(failSaveIn)) return false;
		const uint8_t* p = static_cast<const uint8_t*>(data);
		files[path].assign(p, p + len);
		return true;
	}
	int32_t load(const char* path, void* buf, size_t cap) override {
		auto it = files.find(path);
		if (it == files.end()) return -1;
		const size_t n = it->second.size() < cap ? it->second.size() : cap;
		std::memcpy(buf, it->second.data(), n);
		return (int32_t)n;
	}
	// A power cut: whatever wasn't synced is gone.
	void powerCut() { open_ = false; nowOpen = 0; }
	bool isOpen() const { return open_; }

private:
	static bool hit(int& n) {
		if (n < 0) return false;
		if (n == 0) { n = -1; return true; }
		--n;
		return false;
	}
	std::string path_;
	std::vector<uint8_t> pending_;
	bool open_ = false;
};
