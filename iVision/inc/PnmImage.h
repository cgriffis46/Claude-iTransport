#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace vision {

// A grey image read from or written to a binary PGM (P5), or read from a
// PPM (P6, turned grey with the BT.601 weights 0.299, 0.587, 0.114).
// 8-bit samples only (maxval up to 255). For the bench and the tests; on
// Linux, so std::vector and std::string are fine here.
struct PnmImage {
    uint16_t             width = 0;
    uint16_t             height = 0;
    std::vector<uint8_t> px;   // width x height, packed rows

    bool        load(const std::string& path, std::string* error = nullptr);
    bool        save(const std::string& path) const;   // as P5
    const char* lastError() const { return err_.c_str(); }

private:
    std::string err_;
};

}  // namespace vision
