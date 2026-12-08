/*
 * wifisetup.cpp — see wifisetup.h.
 *
 * The passphrase: the shell hands it to save(), which writes it to the
 * flash (in the clear: the module needs it to join, so it can't be hashed)
 * and wipes its own copies. The thread reads it back for each join, hands
 * it to xWifi::join() and wipes its copy; the driver keeps one for its own
 * rejoins. Anyone who can read the QSPI flash can read it.
 */

#include <new>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "config.h"
#include "log.h"
#include "flash.h"
#include "wifisetup.h"

#if BRINGUP_LITTLEFS

#include "LittleFsBlob.h"
#include "WifiSettings.h"
#include "Ism43362.h"
#include "xWifi.h"
#include "ram2.h"

namespace {

constexpr uint32_t kJoin = 1u << 0, kScan = 1u << 1, kLeave = 1u << 2;
constexpr uint8_t kMaxScan = 10;   // xShell::kMaxNets: what the shell shows

void wipe(void *p, size_t n) {
	volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
	while (n--) *b++ = 0;
}

class BringupWifi : public idisplay::iWifiSetup {
public:
	void init() {
		mu_ = osMutexNew(nullptr);
		if (flash_fs() != nullptr) blob_ = new (blobMem_) LittleFsBlob(*flash_fs(), "/etc/wifi");
		WifiSettings s;
		const LittleFsBlob::Load l = load(s);
		if (l == LittleFsBlob::Load::Ok) {
			stored_ = true;
			strcpy(ssid_, s.ssid);
			log_printf("[wifi] stored network: \"%s\"", s.ssid);
		} else if (l == LittleFsBlob::Load::Failed) {
			log_printf("[wifi] /etc/wifi can't be read: set the network again (wifi setup)");
		}
		s.wipe();
		osThreadAttr_t a = {};
		a.name = "wifiset";
		a.stack_size = 2560;   // LittleFS's calls
		a.priority = osPriorityBelowNormal;
		thread_ = osThreadNew(run, this, &a);
	}

	void attach(xWifi &wifi, eswifi::Ism43362 &chip) {
		osMutexAcquire(mu_, osWaitForever);
		chip_ = &chip;
		wifi_ = &wifi;
		osMutexRelease(mu_);
		osThreadFlagsSet(thread_, kJoin);
	}

	bool startScan() override {
		osMutexAcquire(mu_, osWaitForever);
		const bool ok = wifi_ != nullptr && scanState_ != -2;
		if (ok) scanState_ = -2;
		osMutexRelease(mu_);
		if (ok) osThreadFlagsSet(thread_, kScan);
		return ok;
	}

	int scanResults(idisplay::xWifiNetwork *out, uint8_t max) override {
		osMutexAcquire(mu_, osWaitForever);
		const int n = scanState_;
		for (int i = 0; i < n && i < max && i < kMaxScan; ++i) out[i] = nets_[i];
		osMutexRelease(mu_);
		return n;
	}

	bool save(const char *ssid, const char *pass) override {
		if (blob_ == nullptr) return false;
		WifiSettings s;
		if (strlen(ssid) > 32 || strlen(pass) > 64) return false;
		strcpy(s.ssid, ssid);
		strcpy(s.pass, pass);
		uint8_t buf[WifiSettings::kMaxBlob];
		size_t len = 0;
		bool ok = s.encode(buf, sizeof buf, len) && blob_->save(buf, len);
		wipe(buf, sizeof buf);
		s.wipe();
		if (!ok) return false;
		osMutexAcquire(mu_, osWaitForever);
		stored_ = true;
		strcpy(ssid_, ssid);
		osMutexRelease(mu_);
		log_printf("[wifi] network \"%s\" stored", ssid);
		osThreadFlagsSet(thread_, kJoin);
		return true;
	}

	bool forget() override {
		if (blob_ == nullptr || !blob_->erase()) return false;
		osMutexAcquire(mu_, osWaitForever);
		stored_ = false;
		ssid_[0] = 0;
		osMutexRelease(mu_);
		log_printf("[wifi] stored network removed");
		osThreadFlagsSet(thread_, kLeave);
		return true;
	}

	void status(idisplay::xWifiStatus &out) override {
		out = idisplay::xWifiStatus();
		osMutexAcquire(mu_, osWaitForever);
		out.stored = stored_;
		strcpy(out.ssid, stored_ ? ssid_ : joinedSsid_);
		xWifi *w = wifi_;
		eswifi::Ism43362 *c = chip_;
		osMutexRelease(mu_);
		if (w != nullptr && w->linkUp()) {
			out.joined = true;
			if (!out.stored) strcpy(out.ssid, joinedSsid_);
			out.rssi = c->rssi();
			if (w->hasAddress()) w->address().ip.format(out.address);
		}
	}

private:
	LittleFsBlob::Load load(WifiSettings &s) {
		if (blob_ == nullptr) return LittleFsBlob::Load::Failed;
		uint8_t buf[WifiSettings::kMaxBlob];
		size_t len = 0;
		LittleFsBlob::Load l = blob_->load(buf, sizeof buf, len);
		if (l == LittleFsBlob::Load::Ok && !WifiSettings::decode(buf, len, s)) l = LittleFsBlob::Load::Failed;
		wipe(buf, sizeof buf);
		return l;
	}

	static void run(void *self) { static_cast<BringupWifi *>(self)->loop(); }

	void loop() {
		for (;;) {
			const uint32_t f = osThreadFlagsWait(kJoin | kScan | kLeave, osFlagsWaitAny, osWaitForever);
			if (f & 0x80000000u) continue;   // an error code
			if (f & kLeave) {
				wifi_->leave(5000);
				joinedSsid_[0] = 0;
			}
			if (f & kJoin) join();
			if (f & kScan) scan();
		}
	}

	void join() {
		WifiSettings s;
		const LittleFsBlob::Load l = load(s);
		if (l != LittleFsBlob::Load::Ok) {
			s.wipe();
			if (l == LittleFsBlob::Load::Missing && WIFI_SSID[0] != 0 && strcmp(WIFI_SSID, "your-ssid") != 0) {
				strcpy(s.ssid, WIFI_SSID);   // the firmware's (config.h): nothing stored
				strcpy(s.pass, WIFI_PASS);
			} else {
				log_printf("[wifi] no network to join: log in on this terminal and type wifi setup (or wifi join)");
				return;
			}
		}
		if (!s.autoJoin) { s.wipe(); return; }
		log_printf("[wifi] joining \"%s\"...", s.ssid);
		const uint32_t t0 = osKernelGetTickCount();
		const bool ok = wifi_->join(s.ssid, s.pass, 30000);
		osMutexAcquire(mu_, osWaitForever);
		strcpy(joinedSsid_, s.ssid);
		osMutexRelease(mu_);
		if (ok) {
			// The RSSI comes from CR, polled every linkPollMs once joined: 0 until then.
			log_printf("[wifi] joined \"%s\" in %lu ms", s.ssid, static_cast<unsigned long>(osKernelGetTickCount() - t0));
		} else {
			log_printf("[wifi] join of \"%s\" failed (password, a 2.4 GHz WPA/WPA2 network, in range?); "
			           "the driver tries again every 10 s", s.ssid);
		}
		s.wipe();
	}

	void scan() {
		WifiNetwork found[kMaxScan];
		const int n = wifi_->scan(found, kMaxScan, 20000);
		osMutexAcquire(mu_, osWaitForever);
		for (int i = 0; i < n && i < kMaxScan; ++i) {
			memcpy(nets_[i].ssid, found[i].ssid, sizeof nets_[i].ssid);
			nets_[i].rssi = found[i].rssi;
			nets_[i].channel = found[i].channel;
			nets_[i].security = static_cast<uint8_t>(found[i].security);
		}
		scanState_ = n < 0 ? -1 : n;
		osMutexRelease(mu_);
		log_printf("[wifi] scan: %d networks", n);
	}

	osMutexId_t mu_ = nullptr;
	osThreadId_t thread_ = nullptr;
	alignas(LittleFsBlob) uint8_t blobMem_[sizeof(LittleFsBlob)];
	LittleFsBlob *blob_ = nullptr;
	xWifi *wifi_ = nullptr;
	eswifi::Ism43362 *chip_ = nullptr;
	bool stored_ = false;
	char ssid_[33] = {0};
	char joinedSsid_[33] = {0};
	int scanState_ = -1;
	idisplay::xWifiNetwork nets_[kMaxScan] = {};
};

RAM2_BSS BringupWifi g_setup;
bool g_init = false;

}  // namespace

idisplay::iWifiSetup *wifisetup() { return g_init ? &g_setup : nullptr; }

void wifisetup_init() {
	g_setup.init();
	g_init = true;
}

void wifisetup_attach(xWifi &wifi, eswifi::Ism43362 &chip) {
	if (g_init) g_setup.attach(wifi, chip);
}

#else  // no LittleFS: no store, no setup

idisplay::iWifiSetup *wifisetup() { return nullptr; }
void wifisetup_init() {}
void wifisetup_attach(xWifi &, eswifi::Ism43362 &) {}

#endif
