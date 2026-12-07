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
 */

#include <string.h>
#include "cmsis_os2.h"
#include "log.h"
#include "web.h"
#include "xTagJson.h"
#if BRINGUP_LITTLEFS
#include "HttpLittleFsFiles.h"
#include "LittleFsNor.h"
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
	sc.requestBytes = 1024;    // a GET with the page's tag list and a browser's headers
	sc.stackWords = 1024;      // 4 KB: the tags handler's 1.4 KB of buffers on top of the server's own
	sc.idleTimeoutMs = 3000;   // a browser's spare connection gives its socket back soon
	return sc;
}

WebHmi::WebHmi(xNetInterface &net, idisplay::iTagSource &tags, HttpFileSource *flash, const WebConfig &cfg)
	: cfg_(cfg), tags_(tags), builtIn_(cfg.pages, cfg.pageCount),
	  site_(flash != nullptr ? *flash : static_cast<HttpFileSource &>(builtIn_), flash != nullptr ? &builtIn_ : nullptr),
	  server_(net, serverConfig(cfg)) {}

bool WebHmi::begin() {
	return server_.get("/", home, this) && server_.get("/api/tags", tagsHandler, &tags_) &&
	       server_.get("/*", HttpStaticFiles::handler, &site_) && server_.begin();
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
	char out[1024];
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

bool web_start(xNetInterface &net, idisplay::iTagSource &tags, LittleFsNor *fs, const WebConfig &cfg) {
	HttpFileSource *flash = nullptr;
#if BRINGUP_LITTLEFS
	if (fs != nullptr && fs->mounted()) {
		static HttpLittleFsFiles files(*fs, cfg.root);
		g_install = web_install_pages(files, cfg.pages, cfg.pageCount, cfg.root);
		if (g_install.failed == 0) {
			flash = &files;
		} else {
			// The flash takes no programs (or is full): an older page it
			// still holds (removing it needs programs too) mustn't be served.
			log_printf("[web] serving the firmware's pages only this run");
		}
	}
#else
	(void)fs;
#endif
	static WebHmi web(net, tags, flash, cfg);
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
