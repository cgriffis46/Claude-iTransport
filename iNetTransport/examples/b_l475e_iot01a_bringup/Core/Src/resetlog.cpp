/*
 * resetlog.cpp — the ISM43362's reset reports in files on the flash
 * (resetlog.h).
 */
#include "resetlog.h"
#include <stdio.h>
#include <string.h>

namespace {

const char kPrefix[] = "ISM43362 resets: each the command that stuck, after the commands answered before it.\r\n";

struct Highest {
	uint32_t n = 0;
	size_t size = 0;
};

void highest(const char *name, size_t size, void *ctx) {
	uint32_t n = 0;
	if (!ResetLog::isName(name, &n)) return;
	Highest &h = *static_cast<Highest *>(ctx);
	if (n > h.n) {
		h.n = n;
		h.size = size;
	}
}

uint32_t nextNo(uint32_t n) {
	return n >= 9999 ? 1 : n + 1;
}

uint32_t prevNo(uint32_t n) {
	return n <= 1 ? 9999 : n - 1;
}

} // namespace

bool ResetLog::isName(const char *name, uint32_t *n) {
	if (strlen(name) != 12 || strncmp(name, "wifi", 4) != 0 || strcmp(name + 8, ".txt") != 0) return false;
	uint32_t v = 0;
	for (int i = 4; i < 8; ++i) {
		if (name[i] < '0' || name[i] > '9') return false;
		v = v * 10 + static_cast<uint32_t>(name[i] - '0');
	}
	if (v == 0) return false;
	if (n != nullptr) *n = v;
	return true;
}

void ResetLog::begin() {
	building_ = false;
	if (store_ == nullptr) return;
	if (ready_.load(std::memory_order_acquire)) {   // the last one isn't written yet
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	len_ = 0;
	building_ = true;
}

void ResetLog::line(const char *text) {
	if (!building_) return;
	const size_t room = sizeof buf_ - len_;
	if (room < 2) return;
	size_t n = strlen(text);
	if (n > room - 2) n = room - 2;
	memcpy(buf_ + len_, text, n);
	len_ += n;
	buf_[len_++] = '\r';
	buf_[len_++] = '\n';
}

void ResetLog::end() {
	if (!building_) return;
	building_ = false;
	ready_.store(true, std::memory_order_release);
}

void ResetLog::pathOf(uint32_t n, char *out, size_t cap) const {
	snprintf(out, cap, "%s/wifi%04lu.txt", dir_, static_cast<unsigned long>(n));
}

void ResetLog::scan() {
	Highest h;
	if (!store_->listDir(dir_, highest, &h)) return;   // tried again next time
	scanned_ = true;
	if (h.n == 0) {
		fileNo_ = 1;
		fileSize_ = 0;
	} else {
		fileNo_ = h.n;
		fileSize_ = h.size;
	}
}

bool ResetLog::poll() {
	if (!ready_.load(std::memory_order_acquire)) return false;
	if (store_ == nullptr) {
		ready_.store(false, std::memory_order_release);
		return false;
	}
	if (!scanned_) {
		scan();
		if (!scanned_) {
			failures_.fetch_add(1, std::memory_order_relaxed);
			dropped_.fetch_add(1, std::memory_order_relaxed);
			ready_.store(false, std::memory_order_release);
			return false;
		}
	}
	char path[64];
	if (fileSize_ > 0 && fileSize_ + len_ > fileBytes_) {
		// The next file: the one before the full one goes, so two are kept;
		// one already holding the new number (the count wrapped) goes too.
		fileNo_ = nextNo(fileNo_);
		fileSize_ = 0;
		pathOf(prevNo(prevNo(fileNo_)), path, sizeof path);
		store_->removeLog(path);
		pathOf(fileNo_, path, sizeof path);
		store_->removeLog(path);
	}
	pathOf(fileNo_, path, sizeof path);
	const iLogStore::Result r = store_->appendLog(path, kPrefix, reinterpret_cast<const uint8_t *>(buf_), len_);
	if (r == iLogStore::Result::Busy) return false;   // being downloaded: next poll
	if (r == iLogStore::Result::Ok) {
		fileSize_ += len_ + (fileSize_ == 0 ? sizeof kPrefix - 1 : 0);
		written_.fetch_add(1, std::memory_order_relaxed);
		shownNo_.store(fileNo_, std::memory_order_relaxed);
		ready_.store(false, std::memory_order_release);
		return true;
	}
	failures_.fetch_add(1, std::memory_order_relaxed);
	dropped_.fetch_add(1, std::memory_order_relaxed);
	ready_.store(false, std::memory_order_release);
	return false;
}

ResetLog::Stats ResetLog::stats() const {
	Stats s;
	s.written = written_.load(std::memory_order_relaxed);
	s.dropped = dropped_.load(std::memory_order_relaxed);
	s.failures = failures_.load(std::memory_order_relaxed);
	s.fileNo = shownNo_.load(std::memory_order_relaxed);
	return s;
}

void ResetLog::fileName(char *out) const {
	const uint32_t n = shownNo_.load(std::memory_order_relaxed);
	if (n == 0) {
		out[0] = '\0';
		return;
	}
	snprintf(out, kNameBytes, "wifi%04u.txt", static_cast<unsigned>(n % 10000));
}
