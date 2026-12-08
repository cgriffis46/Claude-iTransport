#pragma once
#include "LittleFsBlob.h"
#include "iUserStore.h"

// iAuth's user table kept in a LittleFsBlob (default /etc/users): the
// blob is the table's own (UserTable::encode(), with its SHA-256 check),
// inside the file's CRC-32. Missing only when no file is there. Header
// only, so inet_littlefs doesn't need iAuth; include it where iauth is
// linked (inet_http links it).
class LittleFsUserStore : public auth::iUserStore {
public:
    explicit LittleFsUserStore(LittleFsNor& fs, const char* path = "/etc/users") : blob_(fs, path) {}
    Load load(uint8_t* buf, size_t cap, size_t& len) override {
        switch (blob_.load(buf, cap, len)) {
            case LittleFsBlob::Load::Ok: return Load::Ok;
            case LittleFsBlob::Load::Missing: return Load::Missing;
            default: return Load::Failed;
        }
    }
    bool save(const uint8_t* buf, size_t len) override { return blob_.save(buf, len); }
    bool erase() override { return blob_.erase(); }

private:
    LittleFsBlob blob_;
};
