CIDE_MOD_DIR := $(USERMOD_DIR)
SRC_USERMOD_C += $(CIDE_MOD_DIR)/modcide.c
SRC_USERMOD_C += $(CIDE_MOD_DIR)/moddev.c
SRC_USERMOD_C += $(CIDE_MOD_DIR)/modrequests.c
SRC_USERMOD_C += $(CIDE_MOD_DIR)/modparts.c
SRC_USERMOD_C += $(CIDE_MOD_DIR)/modsynth.c
# MicroPython's framebuf and random (extmod), for its qstrs and module entry; the build compiles
# the copy tools/gen-micropython.sh puts in micropython_embed/extmod
SRC_USERMOD_C += $(TOP)/extmod/modframebuf.c
SRC_USERMOD_C += $(TOP)/extmod/modrandom.c
SRC_USERMOD_C += $(TOP)/extmod/modos.c
SRC_USERMOD_C += $(TOP)/extmod/modjson.c
SRC_USERMOD_C += $(TOP)/extmod/vfs.c
SRC_USERMOD_C += $(TOP)/extmod/vfs_posix.c
SRC_USERMOD_C += $(TOP)/extmod/vfs_posix_file.c
