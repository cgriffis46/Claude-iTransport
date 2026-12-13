// upy::ProgramConsole: xShell's `prog` commands (idisplay::iPrograms) over a
// program store and the program thread.
//
//   static upy::ProgramConsole progs(programStore, upyThread);
//   shell.setPrograms(&progs);
//
// Uploads go to the store (the shell checks length and CRC first); run and
// stop go to the thread. Called from the shell's thread only.
#pragma once
#include "iProgramRunner.h"
#include "iProgramStore.h"
#include "iPrograms.h"

namespace upy {

class ProgramConsole : public idisplay::iPrograms {
public:
    ProgramConsole(iProgramStore& store, iProgramRunner& runner) : store_(store), runner_(runner) {}

    bool program(uint16_t i, idisplay::xProgramInfo& out) override { return store_.entry(i, out); }
    Result beginUpload(const char* name, uint32_t bytes) override;
    Result uploadData(const uint8_t* data, size_t n) override;
    Result finishUpload() override;
    void cancelUpload() override;
    Result remove(const char* name) override;
    Result run(const char* name) override;
    Result stop() override { return runner_.stop(); }
    // program pump: running 12 s | starting | stopping | none runs; last: pump, done (3 s)
    // passes 1234, 2 over the budget of 50 ms, last 3 ms, longest 61 ms
    // tags: 345 reads, 12 writes, 0 refused
    // heap: 3120 of 16384 B used, most 4100 B
    // error: <the last line of its traceback>   (after a failed run)
    bool statusLine(uint16_t i, char* out, size_t cap) override;

private:
    bool exists(const char* name);
    static bool candidate(const RunnerStatus& s, uint16_t k, char* out, size_t cap);

    iProgramStore& store_;
    iProgramRunner& runner_;
    bool uploading_ = false;
};

}  // namespace upy
