# Only for tools/gen_embed.sh: MicroPython's build scans this module for
# its qstrs and module registration. The firmware compiles modbarcode.c itself.
BARCODE_MOD_DIR := $(USERMOD_DIR)
SRC_USERMOD_C += $(BARCODE_MOD_DIR)/modbarcode.c
CFLAGS_USERMOD += -I$(BARCODE_MOD_DIR)/../../inc
