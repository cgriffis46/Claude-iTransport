# Arm GCC for the QEMU check: the compiler Coral's toolchain file uses
# (9-2020-q2, which is GCC 9.3.1; the xPack build of it works too), with
# Coral's flags for the M7.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARM_GCC_DIR)
if(NOT ARM_GCC_DIR)
    message(FATAL_ERROR "give -DARM_GCC_DIR=<arm-none-eabi-gcc 9.3.1 folder (the one holding bin/)>")
endif()
set(CMAKE_C_COMPILER ${ARM_GCC_DIR}/bin/arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER ${ARM_GCC_DIR}/bin/arm-none-eabi-g++)
set(CMAKE_AR ${ARM_GCC_DIR}/bin/arm-none-eabi-ar CACHE FILEPATH "")
set(CORAL_FLAGS "-mcpu=cortex-m7 -mfloat-abi=hard -mfpu=fpv5-d16 -mthumb -Wall -Wno-psabi -fno-common -ffunction-sections -fdata-sections -ffreestanding -fno-builtin -mapcs-frame --specs=nano.specs")
set(CMAKE_C_FLAGS_INIT "${CORAL_FLAGS} -std=gnu99")
set(CMAKE_CXX_FLAGS_INIT "${CORAL_FLAGS} -fno-rtti -fno-exceptions")
set(CMAKE_C_FLAGS_RELEASE "-g -Os" CACHE STRING "")
set(CMAKE_CXX_FLAGS_RELEASE "-g -Os" CACHE STRING "")
set(CMAKE_EXE_LINKER_FLAGS_INIT "--specs=rdimon.specs -nostartfiles -Wl,--gc-sections")
