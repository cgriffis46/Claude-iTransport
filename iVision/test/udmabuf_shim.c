/* A stand-in for the kernel's /dev/udmabuf, for libcamera_virtual_test on a
 * machine without one (a container: no dma-buf heap, no udmabuf). Loaded
 * with LD_PRELOAD by run_libcamera_virtual.sh only when neither exists.
 *
 * libcamera's DmaBufAllocator (v0.8, dma_buf_allocator.cpp) makes a sealed
 * memfd and asks /dev/udmabuf (UDMABUF_CREATE) for a dma-buf of it. Here
 * the "dma-buf" is the memfd itself (a duplicate): the virtual camera only
 * maps it and writes frames into it, and so does LibcameraCamera, so for
 * the CPU it is the same memory. DMA_BUF_IOCTL_SYNC on those descriptors
 * is answered 0 (there is no cache to manage). Nothing else is touched.
 * On a Pi the CMA heap does this for real.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* Several allocators may each open the device: mark every fd, 1 the device,
 * 2 a buffer made by it. */
static unsigned char g_ours[65536];

static int ours(int fd, unsigned char what) { return fd >= 0 && fd < (int)sizeof g_ours && g_ours[fd] == what; }

static int devOpen(const char* path, int* fd) {
    if (strcmp(path, "/dev/udmabuf") != 0) return 0;
    int (*realOpen)(const char*, int, ...) = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
    *fd = realOpen("/dev/null", O_RDONLY | O_CLOEXEC);
    if (*fd >= 0 && *fd < (int)sizeof g_ours) g_ours[*fd] = 1;
    return 1;
}

int open(const char* path, int flags, ...) {
    mode_t  mode = 0;
    va_list ap;
    va_start(ap, flags);
    if (flags & (O_CREAT | O_TMPFILE)) mode = (mode_t)va_arg(ap, int);
    va_end(ap);
    int fd;
    if (devOpen(path, &fd)) return fd;
    int (*realOpen)(const char*, int, ...) = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
    return realOpen(path, flags, mode);
}

int open64(const char* path, int flags, ...) {
    mode_t  mode = 0;
    va_list ap;
    va_start(ap, flags);
    if (flags & (O_CREAT | O_TMPFILE)) mode = (mode_t)va_arg(ap, int);
    va_end(ap);
    int fd;
    if (devOpen(path, &fd)) return fd;
    int (*realOpen)(const char*, int, ...) = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open64");
    return realOpen(path, flags, mode);
}

int ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    if (req == UDMABUF_CREATE && ours(fd, 1)) {
        const struct udmabuf_create* c = (const struct udmabuf_create*)arg;
        const int                    nfd = fcntl((int)c->memfd, F_DUPFD_CLOEXEC, 0);
        if (nfd >= 0 && nfd < (int)sizeof g_ours) g_ours[nfd] = 2;
        return nfd;
    }
    if (req == DMA_BUF_IOCTL_SYNC && ours(fd, 2)) return 0;
    int (*realIoctl)(int, unsigned long, ...) = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
    return realIoctl(fd, req, arg);
}

int close(int fd) {
    if (fd >= 0 && fd < (int)sizeof g_ours) g_ours[fd] = 0;
    int (*realClose)(int) = (int (*)(int))dlsym(RTLD_NEXT, "close");
    return realClose(fd);
}
