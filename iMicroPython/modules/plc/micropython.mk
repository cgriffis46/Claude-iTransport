# Only for tools/gen_embed.sh: MicroPython's build scans this module for
# its qstrs and module registration. The firmware compiles modplc.c itself.
PLC_MOD_DIR := $(USERMOD_DIR)
SRC_USERMOD_C += $(PLC_MOD_DIR)/modplc.c
CFLAGS_USERMOD += -I$(PLC_MOD_DIR)/../../inc
