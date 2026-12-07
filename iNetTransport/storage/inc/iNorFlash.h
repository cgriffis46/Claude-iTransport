#pragma once
#include <cstddef>
#include <cstdint>

// A NOR flash chip as a block device, as LittleFsNor sees it: 4 KB
// sectors, programs that only clear bits, erases that set a sector to
// 0xFF. SpiNorFlash (one data line, any iBlockTransport) and QspiNorFlash
// (four lines on an iQspiBus) are the two.
//
// Every call waits until it is done (a file system calls its block device
// that way), yielding to other threads meanwhile; call it from one thread
// at a time (LittleFsNor's lock sees to that). false: the operation
// failed, and the implementation's error() says why.
class iNorFlash {
public:
    static constexpr uint32_t kSectorBytes = 4096;

    virtual ~iNorFlash() {}
    virtual uint32_t size() const = 0;                      // bytes; 0 before begin()
    virtual bool read(uint32_t addr, void* buf, size_t len) = 0;
    virtual bool program(uint32_t addr, const void* data, size_t len) = 0;
    virtual bool erase(uint32_t addr) = 0;                  // the 4 KB sector holding addr
    virtual bool powerDown() = 0;                           // the next access wakes it
};
