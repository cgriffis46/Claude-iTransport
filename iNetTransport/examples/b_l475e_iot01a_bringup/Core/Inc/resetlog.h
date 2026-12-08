/*
 * resetlog.h — the ISM43362's resets kept in files on the flash, so the
 * report of one (the command that stuck and the commands answered before
 * it) outlives the console's 32 lines and a restart.
 *
 * The Wi-Fi thread builds a report (begin(), line()..., end()); the
 * bring-up thread writes it (poll()) with iLogStore::appendLog(), so a slow
 * flash never holds up the module. One report waits at a time: one that
 * comes while another waits is dropped and counted.
 *
 * Files <dir>/wifiNNNN.txt (0001..9999), each up to fileBytes; when one is
 * full the next is started and the one before the full one removed, so the
 * newest two are kept. At start the highest number in the folder is taken
 * up again (or the next, if it is full).
 */
#ifndef BRINGUP_RESETLOG_H
#define BRINGUP_RESETLOG_H

#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include "iLogStore.h"

class ResetLog {
public:
	static constexpr size_t kReportBytes = 1024;
	static constexpr size_t kNameBytes = 13;   /* "wifi0001.txt" */

	struct Stats {
		uint32_t written;    /* reports on the flash */
		uint32_t dropped;    /* came while one waited, or didn't fit the store */
		uint32_t failures;   /* appends that failed (a full flash included) */
		uint32_t fileNo;     /* the file in use (0: none yet) */
	};

	/* store: nullptr writes nothing (begin() then drops nothing either: the
	 * reports go nowhere). dir: no trailing '/'. */
	explicit ResetLog(iLogStore *store, const char *dir = "/log", size_t fileBytes = 32768)
	    : store_(store), dir_(dir), fileBytes_(fileBytes) {}

	/* The Wi-Fi thread's side. A line is cut at the report's end; CRLF is
	 * added. */
	void begin();
	void line(const char *text);
	void end();

	/* The bring-up thread's side: writes a waiting report. Busy (a download
	 * of the file): tried again next poll. true: one was written now. */
	bool poll();

	Stats stats() const;
	/* The file in use, "" before the first. */
	void fileName(char *out) const;

	/* "wifiNNNN.txt"? n: its number. */
	static bool isName(const char *name, uint32_t *n = nullptr);

private:
	void scan();
	void pathOf(uint32_t n, char *out, size_t cap) const;

	iLogStore *store_;
	const char *dir_;
	size_t fileBytes_;

	char buf_[kReportBytes];
	size_t len_ = 0;
	bool building_ = false;
	std::atomic<bool> ready_{false};

	bool scanned_ = false;
	uint32_t fileNo_ = 0;
	size_t fileSize_ = 0;

	std::atomic<uint32_t> written_{0}, dropped_{0}, failures_{0}, shownNo_{0};
};

#endif /* BRINGUP_RESETLOG_H */
