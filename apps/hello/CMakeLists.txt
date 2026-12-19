cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hello)

# Build main/ as a relocatable ELF app: build/hello.app.elf
include(elf_loader)
project_elf(hello)
