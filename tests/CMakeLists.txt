add_executable(tiktokencxx_tests
    test.cpp
)

target_link_libraries(tiktokencxx_tests PRIVATE
    tiktokencxx_lib
    GTest::GTest GTest::Main
)

gtest_discover_tests(tiktokencxx_tests)
