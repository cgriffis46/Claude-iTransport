/*
 * shell_pty_host.cpp
 *
 * xShell on a pseudo-terminal, for test_prog_upload.py: tools/prog_upload.py
 * talks to it through pyserial as it would to a board. One user, "root"
 * (admin), whose password is the environment's PTY_PASSWORD; programs
 * uploaded are written to <dir>/<name>.mpy; `prog run` only records the
 * name (<dir>/ran). Prints the terminal's path, then serves for <seconds>.
 *
 *   shell_pty_host <dir> <seconds>
 */
#include <fcntl.h>
#include <signal.h>
#include <termios.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "xShell.h"
#include "plant_hmi.h"

using namespace idisplay;

namespace {

int g_master = -1;
volatile sig_atomic_t g_stop = 0;
void onTerm(int) { g_stop = 1; }

struct PtyUart : iTransport {
    iTransportRxSink* sink = nullptr;
    bool write(const uint8_t* d, size_t n) override {
        while (n > 0) {
            const ssize_t w = ::write(g_master, d, n);
            if (w <= 0) return true;        // the other side went away: dropped
            d += w;
            n -= (size_t)w;
        }
        return true;
    }
    void setRxSink(iTransportRxSink& s) override { sink = &s; }
};

struct NoTags : iTagSource {
    int32_t find(const char*) override { return -1; }
    bool read(int32_t, xTagValue&) override { return false; }
    bool write(int32_t, const xTagValue&) override { return false; }
};

struct MemStore : auth::iUserStore {
    std::vector<uint8_t> data;
    Load load(uint8_t* buf, size_t cap, size_t& n) override {
        if (data.empty()) return Load::Missing;
        if (data.size() > cap) return Load::Failed;
        memcpy(buf, data.data(), data.size());
        n = data.size();
        return Load::Ok;
    }
    bool save(const uint8_t* buf, size_t n) override { data.assign(buf, buf + n); return true; }
    bool erase() override { data.clear(); return true; }
};

struct DirPrograms : iPrograms {
    std::string dir;
    std::string name;
    std::vector<uint8_t> up;
    bool uploading = false;
    std::string path(const std::string& n) const { return dir + "/" + n + ".mpy"; }
    bool program(uint16_t, xProgramInfo&) override { return false; }
    Result beginUpload(const char* n, uint32_t) override { name = n; up.clear(); uploading = true; return Result::Ok; }
    Result uploadData(const uint8_t* d, size_t n) override { up.insert(up.end(), d, d + n); return Result::Ok; }
    Result finishUpload() override {
        if (!uploading) return Result::Failed;
        uploading = false;
        FILE* f = fopen(path(name).c_str(), "wb");
        if (!f) return Result::Failed;
        fwrite(up.data(), 1, up.size(), f);
        fclose(f);
        return Result::Ok;
    }
    void cancelUpload() override { uploading = false; }
    Result remove(const char*) override { return Result::NotFound; }
    Result run(const char* n) override {
        FILE* f = fopen((dir + "/ran").c_str(), "w");
        if (f) { fputs(n, f); fclose(f); }
        return Result::Ok;
    }
    Result stop() override { return Result::NotRunning; }
    bool statusLine(uint16_t, char*, size_t) override { return false; }
};

bool rnd(uint8_t* out, size_t n, void*) {
    static uint32_t s = 12345;
    for (size_t i = 0; i < n; ++i) { s = s * 1103515245u + 12345u; out[i] = (uint8_t)(s >> 16); }
    return true;
}

uint32_t nowMs() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "shell_pty_host <dir> <seconds>\n"); return 2; }
    const char* pw = getenv("PTY_PASSWORD");
    if (!pw || !auth::validPassword(pw)) { std::fprintf(stderr, "PTY_PASSWORD: 8..63 printable\n"); return 2; }
    g_master = posix_openpt(O_RDWR | O_NOCTTY);
    if (g_master < 0 || grantpt(g_master) != 0 || unlockpt(g_master) != 0) { perror("pty"); return 1; }
    const char* slave = ptsname(g_master);
    // Hold the slave open in raw mode so the master never reads EIO between clients.
    const int keep = open(slave, O_RDWR | O_NOCTTY);
    struct termios t;
    tcgetattr(keep, &t);
    cfmakeraw(&t);
    tcsetattr(keep, TCSANOW, &t);

    static NoTags tags;
    static xHmi hmi(plant_hmi, tags);
    static PtyUart uart;
    static xShell shell(uart, hmi, nullptr, "pty");
    static auth::UserTable users;
    static MemStore store;
    static uint8_t scratch[auth::UserTable::kMaxBlob];
    auth::User u;
    auth::makeUser("root", auth::Role::Admin, pw, auth::kMinIterations, rnd, nullptr, u);
    users.add(u);
    auth::saveUsers(users, store, scratch, sizeof scratch);
    xShellAuth a;
    a.users = &users;
    a.store = &store;
    a.loaded = auth::iUserStore::Load::Ok;
    a.scratch = scratch;
    a.scratchCap = sizeof scratch;
    a.random = rnd;
    a.iterations = auth::kMinIterations;
    shell.setAuth(a);
    static DirPrograms progs;
    progs.dir = argv[1];
    shell.setPrograms(&progs);
    shell.begin();

    std::printf("%s\n", slave);
    std::fflush(stdout);
    const uint32_t end = nowMs() + (uint32_t)atoi(argv[2]) * 1000u;
    fcntl(g_master, F_SETFL, fcntl(g_master, F_GETFL) | O_NONBLOCK);
    signal(SIGTERM, onTerm);
    while (!g_stop && (int32_t)(end - nowMs()) > 0) {
        // As on a board: the shell polled every 10 ms, and between two polls
        // no more than a UART at 115200 brings in 10 ms (115 bytes), all of
        // it into the 64 byte ring before the shell reads any.
        uint8_t buf[115];
        const ssize_t n = read(g_master, buf, sizeof buf);
        for (ssize_t i = 0; i < n; ++i) uart.sink->onByteReceived(buf[i]);
        shell.poll(nowMs());
        usleep(10000);
    }
    std::fprintf(stderr, "rx dropped %lu\n", (unsigned long)shell.rxDropped());
    return 0;
}
