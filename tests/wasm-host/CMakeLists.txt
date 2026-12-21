# Runs the real firmware/components/pf_wasm/pf_wasm.c on a PC against
# simulated ESP-IDF calls, with the same WAMR feature set as the firmware.
#
#   (cd firmware && idf.py reconfigure)   # fetches WAMR into managed_components
#   cmake -S tests/wasm-host -B /tmp/wasm-host && cmake --build /tmp/wasm-host
#   /tmp/wasm-host/simhost apps/selftest/build/selftest.wasm apps/crash/build/crash.wasm
cmake_minimum_required(VERSION 3.14)
project(wasm_host C)
get_filename_component(REPO ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)

# keep in sync with firmware/sdkconfig.defaults (CONFIG_WAMR_*)
set(WAMR_BUILD_PLATFORM linux)
set(WAMR_BUILD_TARGET X86_64)
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 1)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_LIBC_BUILTIN 0)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_REF_TYPES 1)
set(WAMR_ROOT_DIR ${REPO}/firmware/managed_components/espressif__wasm-micro-runtime)
include(${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake)
add_library(vmlib ${WAMR_RUNTIME_LIB_SOURCE})

add_executable(simhost sim.c ${REPO}/firmware/components/pf_wasm/pf_wasm.c ${REPO}/firmware/components/pf_wasm/pf_wasm_fs.c)
target_include_directories(simhost PRIVATE shim
    ${REPO}/firmware/components/pf_wasm/include
    ${REPO}/firmware/components/pf_loader/include
    ${WAMR_ROOT_DIR}/core/iwasm/include)
target_link_libraries(simhost vmlib m dl pthread "-Wl,--wrap=os_mmap" "-Wl,--wrap=os_munmap" "-Wl,--wrap=os_mremap")

# stop test: runs an app and requests a stop after N seconds
add_executable(stoptest stoptest.c ${REPO}/firmware/components/pf_wasm/pf_wasm.c ${REPO}/firmware/components/pf_wasm/pf_wasm_fs.c)
get_target_property(_inc simhost INCLUDE_DIRECTORIES)
target_include_directories(stoptest PRIVATE ${_inc})
target_link_libraries(stoptest vmlib m dl pthread "-Wl,--wrap=os_mmap" "-Wl,--wrap=os_munmap" "-Wl,--wrap=os_mremap")
