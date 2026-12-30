cmake_minimum_required(VERSION 3.20)
project(nimblechonk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Include paths: clean core/ + core/platform/ + handling/ separation
# On Windows the real SDK headers are used, so core/platform (the Linux Win32 shim
# headers) is excluded and wincompat/ supplies minimal unistd.h / sys/wait.h stand-ins.
if(WIN32)
    set(NC_INCLUDES
        ${CMAKE_SOURCE_DIR}/wincompat
        ${CMAKE_SOURCE_DIR}/core
        ${CMAKE_SOURCE_DIR}/core/kernels/cpu
        ${CMAKE_SOURCE_DIR}/core/kernels/gpu
        ${CMAKE_SOURCE_DIR}/handling
        ${CMAKE_SOURCE_DIR}/core/prefill
    )
else()
    set(NC_INCLUDES
        ${CMAKE_SOURCE_DIR}/core/platform
        ${CMAKE_SOURCE_DIR}/core
        ${CMAKE_SOURCE_DIR}/core/kernels/cpu
        ${CMAKE_SOURCE_DIR}/core/kernels/gpu
        ${CMAKE_SOURCE_DIR}/handling
        ${CMAKE_SOURCE_DIR}/core/prefill
    )
endif()

# Capture short git commit hash when building inside a git checkout
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE NC_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT NC_GIT_COMMIT)
    set(NC_GIT_COMMIT "linux")
endif()

execute_process(
    COMMAND git status --porcelain
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE NC_GIT_STATUS
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NC_GIT_STATUS)
    set(NC_GIT_DIRTY 1)
else()
    set(NC_GIT_DIRTY 0)
endif()

# Common compiler flags
if(WIN32)
    set(NC_COMMON_FLAGS
        /O2
        /utf-8
        /Zc:__cplusplus
        /DNC_COMMIT="${NC_GIT_COMMIT}"
        /DNC_DIRTY=${NC_GIT_DIRTY}
        /DNC_BUILD_TIME="2026-12-30"
        /FI${CMAKE_SOURCE_DIR}/core/platform/win_build_compat.h
    )
else()
    set(NC_COMMON_FLAGS
        -O3
        -ffp-contract=off
        -Wno-unused-function
        -Wno-unknown-pragmas
        -Wno-sign-compare
        -DNC_COMMIT="${NC_GIT_COMMIT}"
        -DNC_DIRTY=${NC_GIT_DIRTY}
        -DNC_BUILD_TIME="2026-12-30"
        -include ${CMAKE_SOURCE_DIR}/core/platform/crt_compat.h
    )
endif()

# Apply per-file SIMD flags: cpu/avx2/* -> -march=x86-64-v3, cpu/avxvnni/* -> x86-64-v3 + AVX-VNNI, cpu/avx512/* -> -march=x86-64-v4 + VBMI/VNNI/BF16, else -march=native
function(nc_apply_arch_flags target)
    get_target_property(srcs ${target} SOURCES)
    foreach(src ${srcs})
        get_filename_component(fname "${src}" NAME)
        if(MSVC)
            if(src MATCHES "/avx512/" OR fname MATCHES "_avx512\\.cpp$")
                set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
            else()
                set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
            endif()
        elseif(src MATCHES "/avx2/" OR fname MATCHES "_avx2\\.cpp$")
            set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "-march=x86-64-v3")
        elseif(src MATCHES "/avxvnni/")
            set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "-march=x86-64-v3;-mavxvnni")
        elseif(fname MATCHES "bf16_gemm_avx512\\.cpp$")
            set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "-march=x86-64-v4;-mavx512bf16")
        elseif(src MATCHES "/avx512/" OR fname MATCHES "_avx512\\.cpp$")
            set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "-march=x86-64-v4;-mavx512vbmi;-mavx512vnni")
        else()
            set_source_files_properties("${src}" PROPERTIES COMPILE_OPTIONS "-march=native")
        endif()
    endforeach()
endfunction()

# Shared platform library (isolated Linux io_uring/THP/CUDA/NVML/NVRTC dlopen shim;
# on Windows: native nc_platform_* helpers only, real Win32 APIs do the rest)
if(WIN32)
    set(NC_PLATFORM_SRCS core/platform/win_native.cpp)
    set(NC_PLATFORM_LIBS bcrypt psapi ws2_32)
else()
    set(NC_PLATFORM_SRCS core/platform/win_compat.cpp)
    set(NC_PLATFORM_LIBS pthread dl uring)
endif()
add_library(nc_platform STATIC ${NC_PLATFORM_SRCS})
target_include_directories(nc_platform PUBLIC ${NC_INCLUDES})
target_compile_options(nc_platform PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(nc_platform)
target_link_libraries(nc_platform PUBLIC ${NC_PLATFORM_LIBS})

# Core library sources
file(GLOB NC_CORE_SRCS CONFIGURE_DEPENDS
    core/common/*.cpp
    core/load/*.cpp
    core/kernels/gpu/*.cpp
    core/kernels/gpu/blackwell/*.cpp
    core/kernels/gpu/ada/*.cpp
    core/kernels/gpu/ampere/*.cpp
    core/kernels/cpu/*.cpp
    core/kernels/cpu/avx512/*.cpp
    core/kernels/cpu/avxvnni/*.cpp
    core/kernels/cpu/avx2/*.cpp
    core/expfile/*.cpp
    core/tier/*.cpp
    core/prefill/*.cpp
    core/spec/*.cpp
    core/vision/*.cpp
    core/engine/*.cpp
)

add_library(nc_core STATIC ${NC_CORE_SRCS})
target_include_directories(nc_core PUBLIC ${NC_INCLUDES})
target_compile_options(nc_core PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(nc_core)
if(WIN32)
    find_package(PNG REQUIRED)
    find_package(JPEG REQUIRED)
    find_package(WebP CONFIG REQUIRED)
    target_link_libraries(nc_core PUBLIC nc_platform PNG::PNG JPEG::JPEG WebP::webp)
else()
    target_link_libraries(nc_core PUBLIC nc_platform png jpeg webp)
endif()

# Handling library sources (excluding cli/main.cpp)
set(NC_HANDLING_SRCS
    handling/config/yaml_config.cpp
    handling/radix/radix_cache.cpp
    handling/tokenizer/tekken.cpp
    handling/tokenizer/chat.cpp
    handling/telemetry/reporter.cpp
    handling/update/updater.cpp
    handling/api/telemetry.cpp
    handling/api/http_proto.cpp
    handling/api/runtime.cpp
    handling/api/http_server.cpp
)

add_library(nc_handling STATIC ${NC_HANDLING_SRCS})
target_include_directories(nc_handling PUBLIC ${NC_INCLUDES})
target_compile_options(nc_handling PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(nc_handling)
target_link_libraries(nc_handling PUBLIC nc_core)

# Main executable: nimblechonk
add_executable(nimblechonk handling/cli/main.cpp)
target_include_directories(nimblechonk PRIVATE ${NC_INCLUDES})
target_compile_options(nimblechonk PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(nimblechonk)
target_link_libraries(nimblechonk PRIVATE nc_handling)

# Tools
add_executable(xf_expfile tools/xf_expfile.cpp)
target_include_directories(xf_expfile PRIVATE ${NC_INCLUDES})
target_compile_options(xf_expfile PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(xf_expfile)
target_link_libraries(xf_expfile PRIVATE nc_core)

add_executable(xf_expfile2 tools/xf_expfile2.cpp)
target_include_directories(xf_expfile2 PRIVATE ${NC_INCLUDES})
target_compile_options(xf_expfile2 PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(xf_expfile2)
target_link_libraries(xf_expfile2 PRIVATE nc_core)

add_executable(ncx_stream_pack tools/ncx_stream_pack.cpp)
target_include_directories(ncx_stream_pack PRIVATE ${NC_INCLUDES})
target_compile_options(ncx_stream_pack PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(ncx_stream_pack)
target_link_libraries(ncx_stream_pack PRIVATE nc_core)

add_executable(bench_dflash2 tools/bench_dflash2.cpp)
target_include_directories(bench_dflash2 PRIVATE ${NC_INCLUDES})
target_compile_options(bench_dflash2 PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(bench_dflash2)
target_link_libraries(bench_dflash2 PRIVATE nc_handling)

# Linux io_uring + O_DIRECT + IOCP unit test (tests the Linux shim; meaningless on Windows)
if(NOT WIN32)
    add_executable(t_linux_uring tests/t_linux_uring.cpp)
    target_include_directories(t_linux_uring PRIVATE ${NC_INCLUDES})
    target_compile_options(t_linux_uring PRIVATE ${NC_COMMON_FLAGS})
    nc_apply_arch_flags(t_linux_uring)
    target_link_libraries(t_linux_uring PRIVATE nc_platform)
endif()

# Compact expert kernels (AVX2 / AVX-VNNI / AVX-512) against the scalar canonical evaluator
# NB: on Windows this binary currently fast-fails during static initialization (pre-main,
# GS stack-cookie) for reasons not yet root-caused; excluded until fixed. See WINDOWS.md.
if(NOT WIN32)
    add_executable(t_compact tests/t_compact.cpp)
    target_include_directories(t_compact PRIVATE ${NC_INCLUDES})
    target_compile_options(t_compact PRIVATE ${NC_COMMON_FLAGS})
    nc_apply_arch_flags(t_compact)
    target_link_libraries(t_compact PRIVATE nc_core)
endif()

# GPU KV window compaction + YAML config unit test
add_executable(t_radix_kv tests/t_radix_kv.cpp)
target_include_directories(t_radix_kv PRIVATE ${NC_INCLUDES})
target_compile_options(t_radix_kv PRIVATE ${NC_COMMON_FLAGS})
nc_apply_arch_flags(t_radix_kv)
target_link_libraries(t_radix_kv PRIVATE nc_handling)
