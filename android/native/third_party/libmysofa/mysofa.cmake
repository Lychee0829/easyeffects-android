# In-tree build integration for the vendored libmysofa (SOFA impulse support).
#
# libmysofa v1.3.2
#   commit 33974839677da7044ef5a70be7ad5550735aae6e (tag v1.3.2)
#   https://github.com/hoene/libmysofa
#   BSD-3-Clause, see LICENSE in this directory.
#
# Vendored sources live in src/ (upstream v1.3.2 with a small local HDF5
# compatibility patch, only the test programs, docs and cmake install
# machinery were dropped). The local patch:
#   * src/hdf/fractalhead.c: accept HDF5 1.14+ dense attribute headers
#     (flag 0x113) and HDF5 2.0 dense link heaps (7-byte heap IDs with raw
#     link messages) so SOFA files written by current HDF5 tools load.
#   * src/hdf/dataobject.c: accept data layout message version 4 and skip
#     newer datatype messages (reference v5) for DIMENSION_LIST/REFERENCE_LIST
#     attributes that this reader does not need.
# We build with our own explicit source list so the static library works for
# both the host build and the Android NDK build without touching the top-level
# CMakeLists. zlib is required (available in the Android NDK sysroot as -lz).

set(MYSOFA_VENDORED_VERSION 1.3.2)
set(MYSOFA_VENDORED_COMMIT 33974839677da7044ef5a70be7ad5550735aae6e)
set(_mysofa_dir ${CMAKE_CURRENT_LIST_DIR})
set(_mysofa_gen ${CMAKE_CURRENT_BINARY_DIR}/libmysofa-generated)

# reader.c includes a generated config.h carrying the version macros used by
# mysofa_getversion() and the install prefix (unused at runtime here).
file(MAKE_DIRECTORY ${_mysofa_gen})
set(CPACK_PACKAGE_VERSION_MAJOR 1)
set(CPACK_PACKAGE_VERSION_MINOR 3)
set(CPACK_PACKAGE_VERSION_PATCH 2)
configure_file(${_mysofa_dir}/src/config.h.in ${_mysofa_gen}/config.h)
configure_file(${_mysofa_dir}/src/hrtf/mysofa_export.h.in ${_mysofa_gen}/mysofa_export.h)

set(_mysofa_sources
    ${_mysofa_dir}/src/hrtf/reader.c
    ${_mysofa_dir}/src/hdf/superblock.c
    ${_mysofa_dir}/src/hdf/dataobject.c
    ${_mysofa_dir}/src/hdf/btree.c
    ${_mysofa_dir}/src/hdf/fractalhead.c
    ${_mysofa_dir}/src/hdf/gunzip.c
    ${_mysofa_dir}/src/hdf/gcol.c
    ${_mysofa_dir}/src/hrtf/check.c
    ${_mysofa_dir}/src/hrtf/spherical.c
    ${_mysofa_dir}/src/hrtf/lookup.c
    ${_mysofa_dir}/src/hrtf/tools.c
    ${_mysofa_dir}/src/hrtf/kdtree.c
    ${_mysofa_dir}/src/hrtf/neighbors.c
    ${_mysofa_dir}/src/hrtf/interpolate.c
    ${_mysofa_dir}/src/hrtf/resample.c
    ${_mysofa_dir}/src/hrtf/loudness.c
    ${_mysofa_dir}/src/hrtf/minphase.c
    ${_mysofa_dir}/src/hrtf/easy.c
    ${_mysofa_dir}/src/hrtf/cache.c
    ${_mysofa_dir}/src/resampler/speex_resampler.c
)

add_library(mysofa STATIC ${_mysofa_sources})
set_target_properties(mysofa PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    # Upstream relies on M_PI and le64toh() from glibc; build the C sources as
    # GNU C so the host build exposes them as well (NDK defaults to gnu11).
    C_EXTENSIONS ON
)
target_compile_definitions(mysofa PRIVATE _DEFAULT_SOURCE)
target_include_directories(mysofa
    PUBLIC ${_mysofa_dir}/src/hrtf
    PRIVATE
        ${_mysofa_dir}/src
        ${_mysofa_dir}/src/hdf
        ${_mysofa_dir}/src/resampler
        ${_mysofa_gen}
)
# Third-party C code: do not drown our own warnings in upstream noise.
target_compile_options(mysofa PRIVATE $<$<C_COMPILER_ID:GNU,Clang>:-w>)

find_package(ZLIB REQUIRED)
target_link_libraries(mysofa PUBLIC ZLIB::ZLIB)
if(NOT ANDROID)
    target_link_libraries(mysofa PUBLIC m)
endif()

# The Convolver in spatial.cpp talks to libmysofa directly.
target_link_libraries(ee PUBLIC mysofa)

if(EE_BUILD_TESTS)
    set(_convolver_test_src ${_mysofa_dir}/../../tests/test_convolver.cpp)
    if(EXISTS ${_convolver_test_src})
        add_executable(test_convolver ${_convolver_test_src})
        target_link_libraries(test_convolver PRIVATE ee)
        target_compile_definitions(test_convolver PRIVATE
            EE_CONVOLVER_TESTDATA_DIR="${_mysofa_dir}/testdata")
        add_test(NAME test_convolver COMMAND test_convolver)
    endif()
endif()
