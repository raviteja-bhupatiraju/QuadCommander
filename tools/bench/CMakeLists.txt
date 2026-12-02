add_executable(qc_bench bench.cpp)
target_link_libraries(qc_bench PRIVATE qc_core)
qc_configure_target(qc_bench)
