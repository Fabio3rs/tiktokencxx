include(smoke.cmake)

find_package(GTest QUIET)
if(GTest_FOUND)
    include(GoogleTest)
    add_executable(tiktokencxx_tests test.cpp ascii.cpp)
    target_include_directories(tiktokencxx_tests PRIVATE ../src)
    target_compile_definitions(tiktokencxx_tests PRIVATE PCRE2_CODE_UNIT_WIDTH=8)
    target_link_libraries(tiktokencxx_tests PRIVATE tiktokencxx_lib GTest::gtest_main PkgConfig::PCRE2_8)
    if(EXISTS "${TIKTOKENCXX_VOCAB_DIR}/cl100k_base.tiktoken")
        target_compile_definitions(tiktokencxx_tests PRIVATE TEST_CL100K="${TIKTOKENCXX_VOCAB_DIR}/cl100k_base.tiktoken")
    endif()
    gtest_discover_tests(tiktokencxx_tests)
endif()

if(PROJECT_IS_TOP_LEVEL AND TIKTOKENCXX_INSTALL AND NOT CMAKE_CROSSCOMPILING)
    foreach(dir LIBDIR INCLUDEDIR DATADIR DOCDIR)
        if(IS_ABSOLUTE "${CMAKE_INSTALL_${dir}}")
            return()
        endif()
    endforeach()
    add_test(NAME tiktokencxx.installed COMMAND "${CMAKE_COMMAND}"
        "-Dproject_binary=${PROJECT_BINARY_DIR}"
        "-Dtest_binary=${CMAKE_CURRENT_BINARY_DIR}/installed/$<CONFIG>"
        "-Dtest_config=$<CONFIG>"
        "-Dtest_generator=${CMAKE_GENERATOR}"
        "-Dtest_platform=${CMAKE_GENERATOR_PLATFORM}"
        "-Dtest_toolset=${CMAKE_GENERATOR_TOOLSET}"
        "-Dtest_toolchain=${CMAKE_TOOLCHAIN_FILE}"
        "-Dtest_compiler=${CMAKE_CXX_COMPILER}"
        "-Dtest_flags=${CMAKE_CXX_FLAGS}"
        "-Dtest_module=${TIKTOKENCXX_BUILD_MODULE}"
        "-Dtest_libdir=${CMAKE_INSTALL_LIBDIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/installed/run.cmake")
endif()

option(TIKTOKENCXX_TEST_PYTHON "Compare local vocabularies with Python tiktoken 0.14.0" OFF)
if(TIKTOKENCXX_TEST_PYTHON)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(TARGET tiktokencxx_cache_sim)
        add_test(NAME tiktokencxx.cache_sim COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/cache_sim.py" $<TARGET_FILE:tiktokencxx_cache_sim>)
    endif()
    add_test(NAME tiktokencxx.download COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/download.py" "${TIKTOKENCXX_VOCAB_DIR}")
    add_executable(tiktokencxx_compare compare.cpp)
    target_link_libraries(tiktokencxx_compare PRIVATE tiktokencxx_lib)
    if(TIKTOKENCXX_PRECOMPUTE_VOCABULARIES)
        add_dependencies(tiktokencxx_compare tiktokencxx_vocabularies)
    endif()
    add_test(NAME tiktokencxx.python COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/compare.py" $<TARGET_FILE:tiktokencxx_compare> "${TIKTOKENCXX_VOCAB_DIR}" "${packed_dir}")
endif()
