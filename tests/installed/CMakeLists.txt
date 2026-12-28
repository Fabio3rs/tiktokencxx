cmake_minimum_required(VERSION 3.28)
project(tiktokencxx_consumer LANGUAGES CXX)
enable_testing()

if(TIKTOKENCXX_BUILD_MODULE)
    find_package(tiktokencxx 0.2 CONFIG REQUIRED COMPONENTS module)
else()
    find_package(tiktokencxx 0.2 CONFIG REQUIRED)
    if(TARGET tiktokencxx::tiktokencxx_module)
        message(FATAL_ERROR "Unexpected module target")
    endif()
endif()

include(../smoke.cmake)
