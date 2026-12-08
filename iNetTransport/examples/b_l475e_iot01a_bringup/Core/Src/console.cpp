/*
 * console.cpp — see console.h.
 *
 * A new board (or one whose /etc/users was erased) asks at this terminal
 * for its first admin: there is no password in the firmware, and the
 * cable is the proof of presence. A /etc/users that is there but can't be
 * read refuses every login (never taken as "no users"); erasing it is a
 * factory reset (not offered from here yet).
 */

#include "config.h"
#include "console.h"

#if BRINGUP_SHELL

#include <new>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "log.h"
#include "flash.h"
#include "wifisetup.h"
#include "Stm32HalUartTransport.h"
#include "LittleFsUserStore.h"
#include "xHmi.h"
#include "xLogLines.h"
#include "xShell.h"
#include "bringup_hmi.h"

namespace {

using namespace idisplay;

// The console's storage (about 10.6 KB) is in SRAM2, which nothing else
// uses: the 96 KB of SRAM1 is full with the web HMI and the log. The
// section is NOLOAD (the startup code neither copies nor zeroes it), so
// each object is zeroed and built here, by console_start(), before use.
#define RAM2_NOLOAD __attribute__((section(".ram2_noload")))

using Lines = xLogLines<CONSOLE_LOG_LINES, 100>;
alignas(Lines) RAM2_NOLOAD uint8_t g_linesMem[sizeof(Lines)];
Lines *g_lines = nullptr;
osMutexId_t g_linesMutex = nullptr;
volatile bool g_on = false;

alignas(auth::UserTable) RAM2_NOLOAD uint8_t g_usersMem[sizeof(auth::UserTable)];
auth::UserTable *g_users = nullptr;
RAM2_NOLOAD uint8_t g_scratch[auth::UserTable::kMaxBlob];

template <typename T, typename... A>
T *build(uint8_t *mem, A &&...args) {
	memset(mem, 0, sizeof(T));   // as a static's zero initialisation
	return new (mem) T(static_cast<A &&>(args)...);
}

void linesLock(void *) { osMutexAcquire(g_linesMutex, osWaitForever); }
void linesUnlock(void *) { osMutexRelease(g_linesMutex); }

// Salts from the RNG (board_rng_init()).
bool rngFill(uint8_t *out, size_t n, void *) {
	while (n > 0) {
		uint32_t r = 0;
		if (HAL_RNG_GenerateRandomNumber(&hrng, &r) != HAL_OK) return false;
		for (int i = 0; i < 4 && n > 0; ++i, --n) {
			*out++ = static_cast<uint8_t>(r);
			r >>= 8;
		}
	}
	return true;
}

struct Console {
	Stm32HalUartTransport uart{&huart1};
	xHmi hmi;
	xShell shell;
	explicit Console(iTagSource &tags) : hmi(bringup_hmi, tags), shell(uart, hmi, g_lines, "b-l475e") {}
};
alignas(Console) RAM2_NOLOAD uint8_t g_mem[sizeof(Console)];
Console *g_console = nullptr;

void consoleThread(void *) {
	g_console->shell.begin();   // attaches to the UART: reception starts here
	for (;;) {
		g_console->shell.poll(osKernelGetTickCount());
		osDelay(10);
	}
}

}  // namespace

void console_start(iTagSource &tags) {
	memset(g_scratch, 0, sizeof g_scratch);
	g_lines = build<Lines>(g_linesMem);
	g_users = build<auth::UserTable>(g_usersMem);
	g_linesMutex = osMutexNew(nullptr);
	g_lines->setLock(linesLock, linesUnlock, nullptr);
	const bool rng = board_rng_init() != 0;

	LittleFsNor *fs = flash_fs();
	static LittleFsUserStore *store = nullptr;
	auth::iUserStore::Load loaded = auth::iUserStore::Load::Failed;
	if (fs != nullptr) {
		alignas(LittleFsUserStore) RAM2_NOLOAD static uint8_t storeMem[sizeof(LittleFsUserStore)];
		store = build<LittleFsUserStore>(storeMem, *fs);
		loaded = auth::loadUsers(*g_users, *store, g_scratch, sizeof g_scratch);
	}
	log_printf("[console] users: %s%s", loaded == auth::iUserStore::Load::Ok ? "loaded"
	           : loaded == auth::iUserStore::Load::Missing ? "none yet (the first admin is made at this terminal)"
	           : "/etc/users can't be read: no logins", rng ? "" : "; the RNG didn't start: no new passwords");

	g_console = build<Console>(g_mem, tags);
	xShellAuth a;
	a.users = g_users;
	a.store = store;   // nullptr without LittleFS: loaded is Failed then, so nothing is saved
	a.loaded = loaded;
	a.scratch = g_scratch;
	a.scratchCap = sizeof g_scratch;
	a.random = rng ? rngFill : nullptr;
	g_console->shell.setAuth(a);
	g_console->shell.setWifi(wifisetup());

	log_printf("[console] the shell on USART1 from here on; this log with: log [n]");
	g_on = true;   // log_printf() into the ring from here on

	osThreadAttr_t t = {};
	t.name = "console";
	t.stack_size = 3072;   // LittleFS (saving users) and SHA-256 run on it
	t.priority = osPriorityBelowNormal;
	osThreadNew(consoleThread, nullptr, &t);
}

bool console_log(const char *text, size_t len) {
	if (!g_on) return false;
	g_lines->append(text, len);
	return true;
}

#endif
