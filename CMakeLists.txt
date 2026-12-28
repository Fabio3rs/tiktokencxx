# ============================================================
# Project header
# ============================================================

cmake_minimum_required(VERSION 3.28)
project(tiktokencxx VERSION 0.2.0 DESCRIPTION "Byte pair encoding for C++20" LANGUAGES CXX)

include(GNUInstallDirs)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_TESTS "Enable tests" ${PROJECT_IS_TOP_LEVEL})
option(TIKTOKENCXX_BUILD_EXAMPLE "Build the example executable" ${PROJECT_IS_TOP_LEVEL})
option(TIKTOKENCXX_BUILD_MODULE "Build the optional C++20 module (import tiktokencxx;)" OFF)
option(TIKTOKENCXX_SSE2 "Filter vocabulary candidates when the target supports SSE2" ON)
option(TIKTOKENCXX_PIECE_CACHE "Cache short BPE results within large inputs" ON)
option(TIKTOKENCXX_ASCII "Scan unambiguous ASCII words and numbers directly" ON)
option(TIKTOKENCXX_PCRE2_JIT "Use PCRE2 JIT when available" ON)
option(TIKTOKENCXX_BUILD_BENCHMARK "Build the encoding benchmarks" OFF)
option(TIKTOKENCXX_INSTALL "Generate install and package rules" ${PROJECT_IS_TOP_LEVEL})

# ============================================================
# Project configuration
# ============================================================

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_EXTENSIONS ON)

if(PROJECT_IS_TOP_LEVEL AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(SHOULD_ENABLE_SANITIZERS ON)
else()
    set(SHOULD_ENABLE_SANITIZERS OFF)
endif()

option(ENABLE_SANITIZERS "Enable sanitizers" ${SHOULD_ENABLE_SANITIZERS})

if (${CMAKE_CXX_COMPILER_ID} STREQUAL "GNU")
    message(STATUS "Setting G++ flags")
    add_compile_options(-Wall -Werror -Wextra -Wformat-security -Wconversion -Wsign-conversion -Wno-gnu -Wno-gnu-statement-expression)
elseif (${CMAKE_CXX_COMPILER_ID} STREQUAL "MSVC")
    message(STATUS "Setting MSVC flags")
    add_compile_options(/W4 /WX)
elseif (${CMAKE_CXX_COMPILER_ID} STREQUAL "Clang")
    message(STATUS "Setting Clang flags")
    add_compile_options(-Werror -Weverything -Wno-c++98-compat -Wno-c++98-compat-pedantic -Wno-padded -Wno-global-constructors -Wno-exit-time-destructors -Wno-weak-vtables -Wno-documentation -Wno-documentation-unknown-command)
endif()

if(ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(SANITIZER_FLAGS
        -fno-omit-frame-pointer
        -fsanitize=address
        -fsanitize=alignment
        -fsanitize=bool
        -fsanitize=bounds
        -fsanitize=enum
        -fsanitize=float-cast-overflow
        -fsanitize=float-divide-by-zero
        -fsanitize=integer-divide-by-zero
        -fsanitize=leak
        -fsanitize=nonnull-attribute
        -fsanitize=pointer-compare
        -fsanitize=pointer-overflow
        -fsanitize=pointer-subtract
        -fsanitize=return
        -fsanitize=returns-nonnull-attribute
        -fsanitize=shift
        -fsanitize=signed-integer-overflow
        -fsanitize=undefined
        -fsanitize=unreachable
        -fsanitize=vla-bound
        -fsanitize=vptr
        -g
    )

    add_compile_options(${SANITIZER_FLAGS})
    add_link_options(${SANITIZER_FLAGS})

    if (${CMAKE_CXX_COMPILER_ID} STREQUAL "Clang")
        message(STATUS "Setting Clang-specific sanitizer flags")
        add_compile_options(-fsanitize=implicit-conversion -fsanitize=unsigned-integer-overflow)
        add_link_options(-fsanitize=implicit-conversion -fsanitize=unsigned-integer-overflow)
    endif()
endif()

# ============================================================
# Project sources
# ============================================================

include(cmake/Vocabularies.cmake)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PCRE2_8 REQUIRED IMPORTED_TARGET libpcre2-8)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
add_library(tiktokencxx_lib STATIC src/batch.cpp src/bpe.cpp src/lib.cpp src/encoding.cpp src/vocabulary.cpp)
target_include_directories(tiktokencxx_lib PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(tiktokencxx_lib PRIVATE PkgConfig::PCRE2_8 OpenSSL::Crypto Threads::Threads)
target_compile_definitions(tiktokencxx_lib PRIVATE
    TIKTOKENCXX_SSE2=$<BOOL:${TIKTOKENCXX_SSE2}>
    TIKTOKENCXX_PIECE_CACHE=$<BOOL:${TIKTOKENCXX_PIECE_CACHE}>
    TIKTOKENCXX_ASCII=$<BOOL:${TIKTOKENCXX_ASCII}>
    TIKTOKENCXX_PCRE2_JIT=$<BOOL:${TIKTOKENCXX_PCRE2_JIT}>
    PCRE2_CODE_UNIT_WIDTH=8
    TIKTOKENCXX_INSTALL_VOCABS="${CMAKE_INSTALL_FULL_DATADIR}/tiktokencxx/encodings")
if(SANITIZER_FLAGS)
    # Static archives need the sanitizer runtime at the final link.
    target_link_options(tiktokencxx_lib INTERFACE -fsanitize=address,undefined,leak,vptr)
endif()
add_library(tiktokencxx::tiktokencxx ALIAS tiktokencxx_lib)
set_target_properties(tiktokencxx_lib PROPERTIES
    EXPORT_NAME tiktokencxx OUTPUT_NAME tiktokencxx)
target_compile_features(tiktokencxx_lib PUBLIC cxx_std_20)
target_include_directories(tiktokencxx_lib PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

if(TIKTOKENCXX_BUILD_MODULE)
    add_library(tiktokencxx_module STATIC)
    # CMake 3.28 needs explicit usage requirements to rebuild the installed BMI.
    target_compile_features(tiktokencxx_module PUBLIC cxx_std_20)
    target_include_directories(tiktokencxx_module PUBLIC
        "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    add_library(tiktokencxx::tiktokencxx_module ALIAS tiktokencxx_module)
    target_sources(tiktokencxx_module PUBLIC
        FILE_SET CXX_MODULES BASE_DIRS modules FILES modules/tiktokencxx.cppm)
    target_link_libraries(tiktokencxx_module PUBLIC tiktokencxx_lib)
endif()

if(TIKTOKENCXX_BUILD_EXAMPLE)
    add_executable(tiktokencxx src/main.cpp)
    target_link_libraries(tiktokencxx PRIVATE tiktokencxx_lib)
endif()

if(TIKTOKENCXX_BUILD_BENCHMARK)
    add_executable(tiktokencxx_cache_sim benchmarks/cache_sim.cpp)
    add_executable(tiktokencxx_bench benchmarks/enwik.cpp)
    target_link_libraries(tiktokencxx_bench PRIVATE tiktokencxx_lib)
    add_executable(tiktokencxx_batch_bench benchmarks/batch.cpp)
    target_link_libraries(tiktokencxx_batch_bench PRIVATE tiktokencxx_lib)
endif()

if(ENABLE_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(TIKTOKENCXX_INSTALL)
    include(cmake/TiktokencxxInstall.cmake)
    if(PROJECT_IS_TOP_LEVEL)
        include(cmake/TiktokencxxPackaging.cmake)
    endif()
endif()
