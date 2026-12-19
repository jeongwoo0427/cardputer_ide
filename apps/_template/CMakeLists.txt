cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(APPNAME)

# Build main/ as a relocatable ELF app: build/APPNAME.app.elf
include(elf_loader)
project_elf(APPNAME)
