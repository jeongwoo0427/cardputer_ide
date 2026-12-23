# minimp3 by lieff (CC0 1.0, see LICENSE): MP3 decoding for the Music app
idf_component_register(SRCS "minimp3.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-maybe-uninitialized)
