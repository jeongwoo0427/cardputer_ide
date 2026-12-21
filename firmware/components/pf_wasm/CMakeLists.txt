idf_component_register(
    SRCS "pf_wasm.c" "pf_wasm_dev.c" "pf_wasm_fs.c" "pf_wasm_net.c" "pf_wasm_parts.c"
    INCLUDE_DIRS "include"
    REQUIRES pf_loader
    PRIV_REQUIRES pf_board pf_appapi espressif__wasm-micro-runtime esp_driver_gpio esp_timer esp_hw_support soc vfs
)

# linear memory comes from the block reserved at boot (pf_arena), see pf_wasm.c
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=os_mmap" "-Wl,--wrap=os_munmap" "-Wl,--wrap=os_mremap")
