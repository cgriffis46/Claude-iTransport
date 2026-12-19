#include "PnmImage.h"
#include <cstdio>

namespace vision {

namespace {
// The next header number, skipping white space and # comments.
bool number(const uint8_t* b, size_t n, size_t& i, unsigned& out) {
    while (i < n) {
        if (b[i] == '#') {
            while (i < n && b[i] != '\n') ++i;
        } else if (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n') {
            ++i;
        } else {
            break;
        }
    }
    if (i >= n || b[i] < '0' || b[i] > '9') return false;
    unsigned v = 0;
    while (i < n && b[i] >= '0' && b[i] <= '9') {
        v = v * 10 + (b[i] - '0');
        if (v > 100000) return false;
        ++i;
    }
    out = v;
    return true;
}
}  // namespace

// With stdio, not <fstream>: on the Coral board an ifstream pulls about
// 130 KB of iostreams and locales into the M7's code memory.
bool PnmImage::load(const std::string& path, std::string* error) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) {
        err_ = "can't open " + path;
        if (error) *error = err_;
        return false;
    }
    std::vector<uint8_t> b;
    uint8_t              chunk[4096];
    size_t               n;
    while ((n = std::fread(chunk, 1, sizeof chunk, f)) > 0) b.insert(b.end(), chunk, chunk + n);
    const bool readError = std::ferror(f) != 0;
    std::fclose(f);
    if (readError) {
        err_ = "can't read " + path;
        if (error) *error = err_;
        return false;
    }
    return parse(b.data(), b.size(), path, error);
}

bool PnmImage::parse(const uint8_t* b, size_t n, const std::string& name, std::string* error) {
    err_.clear();
    unsigned w = 0, h = 0, maxval = 0;
    size_t   i = 2;
    if (b == nullptr || n < 2 || b[0] != 'P' || (b[1] != '5' && b[1] != '6')) {
        err_ = name + ": not a binary PGM or PPM";
    } else if (!number(b, n, i, w) || !number(b, n, i, h) || !number(b, n, i, maxval) || w == 0 || h == 0 ||
               w > 65535 || h > 65535 || maxval == 0 || maxval > 255) {
        err_ = name + ": bad header (8-bit only)";
    } else {
        ++i;   // the one white space byte after maxval
        const bool   colour = b[1] == '6';
        const size_t need = static_cast<size_t>(w) * h * (colour ? 3 : 1);
        if (n < i || n - i < need) {
            err_ = name + ": file cut short";
        } else {
            width = static_cast<uint16_t>(w);
            height = static_cast<uint16_t>(h);
            px.resize(static_cast<size_t>(w) * h);
            for (size_t p = 0; p < px.size(); ++p) {
                unsigned v;
                if (colour) {
                    const uint8_t* c = &b[i + 3 * p];
                    v = (299u * c[0] + 587u * c[1] + 114u * c[2] + 500u) / 1000u;
                } else {
                    v = b[i + p];
                }
                px[p] = static_cast<uint8_t>(maxval == 255 ? v : (v * 255u + maxval / 2) / maxval);
            }
        }
    }
    if (error) *error = err_;
    return err_.empty();
}

bool PnmImage::save(const std::string& path) const {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    std::fprintf(f, "P5\n%u %u\n255\n", width, height);
    const bool ok = std::fwrite(px.data(), 1, px.size(), f) == px.size();
    return std::fclose(f) == 0 && ok;
}

}  // namespace vision
