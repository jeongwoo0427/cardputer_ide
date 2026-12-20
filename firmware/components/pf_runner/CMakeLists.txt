idf_component_register(
    SRCS "pf_runner.c"
    INCLUDE_DIRS "include"
    REQUIRES pf_loader
    PRIV_REQUIRES pf_wasm pf_python pf_log pf_board pf_appapi pthread
)
