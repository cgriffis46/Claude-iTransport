/*
 * console.h — the serial terminal on USART1 (the ST-LINK's virtual COM
 * port, 115200 8N1): iDisplay's xShell with iAuth's logins, the users in
 * /etc/users on LittleFS, the Wi-Fi commands and screen (wifisetup.h), and
 * the log's last lines (`log [n]`). BRINGUP_SHELL (CMake's TERMINAL_SHELL,
 * on with LittleFS and the web HMI).
 *
 * Once the console runs, log_printf() no longer writes to USART1 (two
 * writers would garble each other and a typed password's line): its lines
 * go to the console's ring, read with `log`. Lines before that, and
 * panics, still go straight out.
 */
#ifndef BRINGUP_CONSOLE_H
#define BRINGUP_CONSOLE_H

#include <stddef.h>
#include "config.h"

namespace idisplay { class iTagSource; }

#if BRINGUP_SHELL
// After flash_start() and wifisetup_init(): loads the users and starts the
// shell's thread. tags: the HMI's (the shell's tags/get/set).
void console_start(idisplay::iTagSource &tags);

// log.cpp's way in: true when the console took the line.
bool console_log(const char *text, size_t len);
#else
inline bool console_log(const char *, size_t) { return false; }
#endif

#endif
