#pragma once
#include <cstddef>
#include <cstdint>

// A byte-addressable memory that keeps its contents without power and is
// written in place, with no erase: an SPI FRAM (SpiFram), and later a
// battery-backed SRAM or an STM32's backup registers. NvRamBlobStore keeps
// a blob on one.
//
// Every call waits until it is done (bounded by the implementation's
// timeouts), yielding meanwhile; call it from one thread at a time.
// false: it failed, and the implementation's error() says why.
class iNvRam {
public:
    virtual ~iNvRam() {}
    virtual uint32_t size() const = 0;   // bytes; 0 before begin()
    virtual bool read(uint32_t addr, void* buf, size_t len) = 0;
    virtual bool write(uint32_t addr, const void* data, size_t len) = 0;
};
