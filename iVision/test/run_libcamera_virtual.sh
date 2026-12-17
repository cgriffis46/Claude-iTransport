#!/bin/sh
# Runs libcamera_virtual_test ($1), working round what a container lacks:
#  - no /sys/.../media/devices: libcamera's camera manager won't start
#    without one (device_enumerator_sysfs.cpp), so the test runs in a mount
#    namespace of its own with an empty one (needs unshare and root);
#  - no dma-buf heap and no /dev/udmabuf: libcamera can't allocate buffers,
#    so the stand-in ($2, udmabuf_shim.c) is preloaded.
# On a Pi (or any machine with both) the test runs as it is.
set -e
test_bin=$1
shim=$2

have_media=0
for d in /sys/subsystem/media/devices /sys/bus/media/devices /sys/class/media/devices; do
    [ -d "$d" ] && have_media=1
done
have_dma=0
if [ -e /dev/udmabuf ] || [ -e /dev/dma_heap/system ] || [ -e /dev/dma_heap/linux,cma ]; then have_dma=1; fi

if [ "$have_dma" = 0 ]; then
    echo "run_libcamera_virtual: no dma-buf provider here: using the udmabuf stand-in"
    export LD_PRELOAD="$shim"
fi
if [ "$have_media" = 1 ]; then
    exec "$test_bin"
fi
echo "run_libcamera_virtual: no media devices folder here: an empty one in a mount namespace"
exec unshare -m sh -c 'mount -t tmpfs none /sys/class && mkdir -p /sys/class/media/devices && exec "$0"' "$test_bin"
