# RNNoise integration (owned by the RNNoise workstream).
#
# Vendored from xiph/rnnoise at commit 70f1d256acd4b34a572f999a05c87bf00b67730d
# (model blob 0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37).
# The built-in default model is the upstream half-size "little" model
# (src/rnnoise_data_little.c renamed to src/rnnoise_data.c). Custom .rnnn
# models are also loadable at runtime through rnnoise_model_from_file().

set(RNNOISE_ROOT ${CMAKE_CURRENT_LIST_DIR})

set(RNNOISE_SOURCES
    ${RNNOISE_ROOT}/src/celt_lpc.c
    ${RNNOISE_ROOT}/src/denoise.c
    ${RNNOISE_ROOT}/src/kiss_fft.c
    ${RNNOISE_ROOT}/src/nnet.c
    ${RNNOISE_ROOT}/src/nnet_default.c
    ${RNNOISE_ROOT}/src/parse_lpcnet_weights.c
    ${RNNOISE_ROOT}/src/pitch.c
    ${RNNOISE_ROOT}/src/rnn.c
    ${RNNOISE_ROOT}/src/rnnoise_data.c
    ${RNNOISE_ROOT}/src/rnnoise_tables.c
)

target_sources(ee PRIVATE ${RNNOISE_SOURCES})
target_include_directories(ee PRIVATE
    ${RNNOISE_ROOT}/include
    ${RNNOISE_ROOT}/src
)

# Third-party C code: keep the project's warning level, but do not let it
# spam the build. The library is compiled with the default C codepath on all
# ABIs (no x86 RTCD, no USE_WEIGHTS_FILE so the built-in model is present).
set_source_files_properties(${RNNOISE_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")

if(EE_BUILD_TESTS)
    find_package(Threads REQUIRED)
    add_executable(ee_rnnoise_tests tests/test_noise_reduction.cpp)
    target_link_libraries(ee_rnnoise_tests PRIVATE ee Threads::Threads)
    target_include_directories(ee_rnnoise_tests PRIVATE ${RNNOISE_ROOT}/src)
    add_test(NAME ee_rnnoise_tests COMMAND ee_rnnoise_tests)
endif()
