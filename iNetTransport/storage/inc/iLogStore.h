#pragma once
#include <cstddef>
#include <cstdint>

// The files a log (CsvDayLog) is kept in: appended to, listed, removed.
// HttpLittleFsFiles implements it, so the log's files are the web server's
// files too (downloaded while they grow).
class iLogStore {
public:
    enum class Result : uint8_t {
        Ok,
        Busy,      // the file is being read (a download): nothing done, try later
        NoSpace,   // the file system is full: nothing appended
        Failed,    // anything else
    };

    // Appends len bytes to path, making it (and its folders) if missing; a
    // file that is new or empty gets prefix first (a CSV's header line;
    // nullptr: none). All or nothing: the file is as it was or has all of
    // it, and it is on the storage when this returns.
    virtual Result appendLog(const char* path, const char* prefix, const uint8_t* data, size_t len) = 0;

    // fn(name, size) for each file directly in dir (the name without the
    // folder; hidden files left out), in no particular order. A missing
    // folder has no files. fn runs holding the store's lock: it must not
    // call the store. false: the store couldn't be read.
    typedef void (*FileFn)(const char* name, size_t size, void* ctx);
    virtual bool listDir(const char* dir, FileFn fn, void* ctx) = 0;

    // Removes a file. Busy while it is being read.
    virtual Result removeLog(const char* path) = 0;

    // The store's size and what is free, in bytes. false: unknown.
    virtual bool space(uint64_t& total, uint64_t& free) = 0;

protected:
    ~iLogStore() = default;
};
