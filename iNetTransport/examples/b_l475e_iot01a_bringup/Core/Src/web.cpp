/*
 * web.cpp — the bring-up's web HMI: iDisplay's JSON-described HMI
 * (hmi/bringup.json, drawn in the browser by hmi_gen.py's preview page and
 * hmi_render.js) with the board's values from GET /api/tags.
 *
 * The page lives on the QSPI flash (LittleFS, /www/hmi.html and its gzipped
 * twin), served before the firmware's own copy; the firmware puts its copy
 * there at every start where the flash's differs (a new firmware brings a
 * new page). Plain HTTP and read only: the page's Live mode never writes
 * (its edits change only the samples), so no login is asked for and nothing
 * secret is sent. Uploads (HttpFileAdmin) need WebAuth, which wants HTTPS:
 * not in this firmware.
 *
 * The data log's CSV files (datalog.cpp) are on the same file system, so
 * /log/<name> downloads one like any page (while it grows: an append waits
 * for the download to finish); /logs lists them.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cmsis_os2.h"
#include "log.h"
#include "ram2.h"
#include "resetlog.h"
#include "web.h"
#include "xTagJson.h"
#if BRINGUP_LITTLEFS
#include "HttpLittleFsFiles.h"
#endif

#if BRINGUP_LITTLEFS
namespace {

// true: path on the flash holds exactly size bytes equal to data.
bool sameOnFlash(HttpLittleFsFiles &files, const char *path, const uint8_t *data, size_t size) {
	size_t have = 0;
	void *f = files.open(path, have);
	if (f == nullptr) return false;
	bool same = have == size;
	uint8_t buf[128];
	for (size_t off = 0; same && off < size;) {
		const size_t want = size - off < sizeof buf ? size - off : sizeof buf;
		const size_t got = files.read(f, off, buf, want);
		same = got == want && memcmp(buf, data + off, got) == 0;
		off += got;
	}
	files.close(f);
	return same;
}

} // namespace

WebInstall web_install_pages(HttpLittleFsFiles &files, const HttpMemoryFiles::File *pages, size_t count,
                             const char *root) {
	WebInstall r = {};
	for (size_t i = 0; i < count; ++i) {
		const HttpMemoryFiles::File &p = pages[i];
		const uint32_t t0 = osKernelGetTickCount();
		if (sameOnFlash(files, p.path, p.data, p.size)) {
			++r.same;
			log_printf("[web] %s%s: on the flash already (%lu B)", root, p.path, static_cast<unsigned long>(p.size));
		} else if (files.writeFile(p.path, p.data, p.size) && sameOnFlash(files, p.path, p.data, p.size)) {
			++r.written;
			log_printf("[web] %s%s: written to the flash (%lu B, %lu ms)", root, p.path,
			           static_cast<unsigned long>(p.size), static_cast<unsigned long>(osKernelGetTickCount() - t0));
		} else {
			// A different page left on the flash would be served before the
			// firmware's: take it away.
			++r.failed;
			files.remove(p.path);
			log_printf("[web] %s%s: writing it to the flash failed: served from the firmware", root, p.path);
		}
	}
	return r;
}
#endif

xHttpServer::Config WebHmi::serverConfig(const WebConfig &cfg) {
	xHttpServer::Config sc;
	sc.port = cfg.port;
	sc.maxClients = cfg.clients;
	sc.maxRequestsPerConnection = cfg.requestsPerConnection;
	sc.requestBytes = 1024;    // a GET with the page's tag list and a browser's headers
	sc.stackWords = 1280;      // 5 KB: the tags handler's 2.4 KB of buffers on top of the server's own
	sc.idleTimeoutMs = 3000;   // a browser's spare connection gives its socket back soon
	return sc;
}

WebHmi::WebHmi(xNetInterface &net, idisplay::iTagSource &tags, HttpFileSource *flash, const WebConfig &cfg)
	: cfg_(cfg), tags_(tags), builtIn_(cfg.pages, cfg.pageCount),
	  site_(flash != nullptr ? *flash : static_cast<HttpFileSource &>(builtIn_), flash != nullptr ? &builtIn_ : nullptr),
	  server_(net, serverConfig(cfg)) {}

bool WebHmi::begin() {
	bool ok = server_.get("/", home, this) && server_.get("/api/tags", tagsHandler, &tags_);
	if (ok && cfg_.logs != nullptr) {
		ok = server_.get("/logs", logsPage, this) && server_.get("/api/logs", logsJson, this);
	}
	return ok && server_.get("/*", HttpStaticFiles::handler, &site_) && server_.begin();
}

namespace {

// The log's files as listDir() gives them, kept newest first: the dated
// ("20261207.csv") by date, then the undated ("b00042.csv", records made
// before the time was known) by start number. Only names of that form, so
// nothing needs escaping in the page or the JSON.
struct LogEntry {
	char name[13];
	uint32_t size;
};
struct LogList {
	LogEntry e[WebHmi::kMaxListed];
	size_t n = 0;
	size_t more = 0;   // files left out (older than the last listed)
	bool ok = false;
};

// "YYYYMMDD.csv" or "bNNNNN.csv" (CsvDayLog::fileName()'s), or the Wi-Fi
// module's reset reports, "wifiNNNN.txt" (resetlog.h).
bool csvName(const char *s) {
	const bool undated = s[0] == 'b';
	const size_t digits = undated ? 5 : 8, from = undated ? 1 : 0;
	if (strlen(s) != from + digits + 4 || strcmp(s + from + digits, ".csv") != 0) return false;
	for (size_t i = from; i < from + digits; ++i) {
		if (s[i] < '0' || s[i] > '9') return false;
	}
	return true;
}

bool logName(const char *s) {
	return csvName(s) || ResetLog::isName(s);
}

// 0 dated, 1 undated, 2 reset reports.
int kind(const char *s) {
	return ResetLog::isName(s) ? 2 : s[0] == 'b' ? 1 : 0;
}

// true: a goes before b (newer; the CSV files first).
bool newer(const char *a, const char *b) {
	const int ka = kind(a), kb = kind(b);
	if (ka != kb) return ka < kb;
	return strcmp(a, b) > 0;
}

void addEntry(const char *name, size_t size, void *ctx) {
	LogList &l = *static_cast<LogList *>(ctx);
	if (!logName(name)) return;
	size_t at = l.n;
	while (at > 0 && newer(name, l.e[at - 1].name)) --at;
	if (at == WebHmi::kMaxListed) {   // older than every one listed
		++l.more;
		return;
	}
	if (l.n == WebHmi::kMaxListed) {
		++l.more;   // the oldest listed falls off
	} else {
		++l.n;
	}
	memmove(&l.e[at + 1], &l.e[at], (l.n - 1 - at) * sizeof l.e[0]);
	memcpy(l.e[at].name, name, 13);
	l.e[at].size = static_cast<uint32_t>(size);
}

void listLogs(const WebConfig &cfg, LogList &l) {
	l.ok = cfg.logs->listDir(cfg.logDir, addEntry, &l);
}

// "2026-12-07" for a dated name, "start 42" for an undated one.
void describe(const char *name, char *out) {
	uint32_t r = 0;
	if (ResetLog::isName(name, &r)) {
		snprintf(out, 24, "Wi-Fi resets %lu", static_cast<unsigned long>(r));
	} else if (name[0] == 'b') {
		unsigned long n = strtoul(name + 1, nullptr, 10);
		snprintf(out, 24, "start %lu (no time)", n);
	} else {
		snprintf(out, 24, "%.4s-%.2s-%.2s", name, name + 4, name + 6);
	}
}

} // namespace

void WebHmi::logsPage(const HttpRequest &, HttpResponse &res, void *ctx) {
	const WebConfig &cfg = static_cast<WebHmi *>(ctx)->cfg_;
	LogList l;
	listLogs(cfg, l);
	if (!l.ok) {
		res.status(503).send("text/plain", "the log's folder can't be read\n");
		return;
	}
	res.header("Cache-Control", "no-store");
	if (!res.begin("text/html; charset=utf-8")) return;
	res.print("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
	          "content=\"width=device-width\"><title>Data log</title><style>body{font-family:sans-serif;"
	          "margin:1em}td,th{padding:.2em .8em;text-align:left}td.n{text-align:right}</style></head><body>"
	          "<h1>Data log</h1><p>CSV files, a day each (UTC), newest first; then the Wi-Fi module's reset "
	          "reports. <a href=\"/\">HMI</a></p>");
	if (l.n == 0) {
		res.print("<p>No files yet.</p>");
	} else {
		res.print("<table><tr><th>Day</th><th>File</th><th>Bytes</th></tr>");
		for (size_t i = 0; i < l.n; ++i) {
			char what[24];
			describe(l.e[i].name, what);
			res.printf("<tr><td>%s</td><td><a href=\"%s/%s\" download>%s</a></td><td class=\"n\">%lu</td></tr>", what,
			           cfg.logDir, l.e[i].name, l.e[i].name, static_cast<unsigned long>(l.e[i].size));
		}
		res.print("</table>");
	}
	if (l.more > 0) res.printf("<p>%lu older file(s) not listed.</p>", static_cast<unsigned long>(l.more));
	res.print("</body></html>\n");
	res.end();
}

void WebHmi::logsJson(const HttpRequest &, HttpResponse &res, void *ctx) {
	const WebConfig &cfg = static_cast<WebHmi *>(ctx)->cfg_;
	LogList l;
	listLogs(cfg, l);
	if (!l.ok) {
		res.status(503).send("text/plain", "the log's folder can't be read\n");
		return;
	}
	res.header("Cache-Control", "no-store");
	if (!res.begin("application/json")) return;
	res.printf("{\"dir\":\"%s\",\"files\":[", cfg.logDir);
	for (size_t i = 0; i < l.n; ++i) {
		res.printf("%s{\"name\":\"%s\",\"size\":%lu}", i == 0 ? "" : ",", l.e[i].name,
		           static_cast<unsigned long>(l.e[i].size));
	}
	res.printf("],\"more\":%lu}", static_cast<unsigned long>(l.more));
	res.end();
}

void WebHmi::home(const HttpRequest &, HttpResponse &res, void *ctx) {
	const char *to = static_cast<WebHmi *>(ctx)->cfg_.home;
	res.status(302).header("Location", to).header("Cache-Control", "no-store").send("text/plain", to);
}

void WebHmi::tagsHandler(const HttpRequest &req, HttpResponse &res, void *ctx) {
	// The names as they arrived (percent-encoded, comma separated): what
	// writeTagsJson() takes. The page sends only names=, so it is usually
	// the rest of the query and is used where it is; otherwise copied out.
	const char *names = nullptr;
	for (const char *p = req.query(); p != nullptr && *p != '\0';) {
		if (strncmp(p, "names=", 6) == 0) {
			names = p + 6;
			break;
		}
		p = strchr(p, '&');
		if (p != nullptr) ++p;
	}
	if (names == nullptr) {
		res.status(400).send("text/plain", "names=a,b,... wanted\n");
		return;
	}
	char copy[384];
	const char *end = strchr(names, '&');
	if (end != nullptr) {
		const size_t n = static_cast<size_t>(end - names);
		if (n >= sizeof copy) {
			res.status(414).send("text/plain", "too many names\n");
			return;
		}
		memcpy(copy, names, n);
		copy[n] = '\0';
		names = copy;
	}
	char out[kTagsJsonBytes];
	const size_t n = idisplay::writeTagsJson(*static_cast<idisplay::iTagSource *>(ctx), names, out, sizeof out);
	if (n == 0) {
		res.status(500).send("text/plain", "the answer doesn't fit: ask for fewer tags\n");
		return;
	}
	res.header("Cache-Control", "no-store").send("application/json", out, n);
}

// --- the bring-up's one ------------------------------------------------------

namespace {

WebHmi *g_web = nullptr;
WebInstall g_install = {};

void daemon(void *arg) {
	static_cast<WebHmi *>(arg)->run();
}

} // namespace

bool web_start(xNetInterface &net, idisplay::iTagSource &tags, HttpLittleFsFiles *files, const WebConfig &cfg) {
	HttpFileSource *flash = nullptr;
#if BRINGUP_LITTLEFS
	if (files != nullptr) {
		g_install = web_install_pages(*files, cfg.pages, cfg.pageCount, cfg.root);
		if (g_install.failed == 0) {
			flash = files;
		} else {
			// The flash takes no programs (or is full): an older page it
			// still holds (removing it needs programs too) mustn't be served.
			log_printf("[web] serving the firmware's pages only this run");
		}
	}
#else
	(void)files;
#endif
	WebConfig c = cfg;
	if (flash == nullptr) c.logs = nullptr;   // its files wouldn't be served
	RAM2_BSS static WebHmi web(net, tags, flash, c);
	if (!web.begin()) {
		log_printf("[web] the server's buffers don't fit in the FreeRTOS heap");
		return false;
	}
	osThreadAttr_t a = {};
	a.name = "web";
	a.stack_size = 1536;
	a.priority = osPriorityNormal;
	if (osThreadNew(daemon, &web, &a) == nullptr) {
		log_printf("[web] no daemon thread: FreeRTOS heap");
		return false;
	}
	g_web = &web;
	return true;
}

void web_stop() {
	if (g_web != nullptr) g_web->stop();
}

WebInstall web_install_result() {
	return g_install;
}

xHttpServer::Stats web_stats() {
	if (g_web == nullptr) return xHttpServer::Stats{};
	return g_web->stats();
}
