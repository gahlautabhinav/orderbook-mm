include(GoogleTest)

add_executable(lob_tests test_smoke.cpp test_book.cpp test_differential.cpp test_itch.cpp test_gen.cpp)
target_link_libraries(lob_tests PRIVATE lob GTest::gtest_main)
gtest_discover_tests(lob_tests)
