# A MeshCore node on a RAK4631 (nRF52840 + SX1262) under Zephyr: the
# iRadio sx126x driver on ZephyrSpiBlockTransport, meshcore::Node and
# xMeshNode in a CMSIS-RTOS2 thread. See src/main.cpp.
#
# Build (Zephyr v4.4.2 checked; any recent Zephyr with CMSIS-RTOS2 should do):
#   west build -b rak4631/nrf52840 iRadio/examples/zephyr/rak4631_meshcore
# or without west:
#   cmake -B build -GNinja -DBOARD=rak4631/nrf52840 \
#         -DZEPHYR_MODULES="<hal_nordic>;<cmsis_6>;<cmsis>" iRadio/examples/zephyr/rak4631_meshcore
#   ninja -C build
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rak4631_meshcore LANGUAGES C CXX)

# The repository's root, four folders up.
get_filename_component(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)

target_sources(app PRIVATE
    src/main.cpp
    ${REPO}/iTransport/itransport/hw/zephyr/src/ZephyrSpiBlockTransport.cpp
    ${REPO}/iRadio/meshcore/src/MeshPacket.cpp
    ${REPO}/iRadio/meshcore/src/MeshCrypto.cpp
    ${REPO}/iRadio/meshcore/src/MeshIdentity.cpp
    ${REPO}/iRadio/meshcore/src/MeshMessages.cpp
    ${REPO}/iRadio/meshcore/src/MeshNode.cpp
    ${REPO}/iRadio/third_party/monocypher/monocypher.c
    ${REPO}/iRadio/third_party/monocypher/monocypher-ed25519.c
)
target_include_directories(app PRIVATE
    ${REPO}/iTransport/itransport/inc
    ${REPO}/iTransport/itransport/hw/zephyr/inc
    ${REPO}/isensor/inc
    ${REPO}/iRadio/rfm95/inc
    ${REPO}/iRadio/sx126x/inc
    ${REPO}/iRadio/meshcore/inc
    ${REPO}/iRadio/crypto/inc
    ${REPO}/iRadio/third_party/monocypher
    ${REPO}/iRadio/hw/zephyr/inc
    ${ZEPHYR_BASE}/include/zephyr/portability   # cmsis_os2.h, as Zephyr's CMSIS-RTOS2 samples do
)
