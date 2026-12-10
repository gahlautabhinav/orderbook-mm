include(GoogleTest)
find_package(Threads REQUIRED)

add_executable(lob_tests test_smoke.cpp test_book.cpp test_differential.cpp test_itch.cpp test_gen.cpp
                         test_spsc.cpp test_pipeline.cpp test_id_map.cpp test_mm.cpp)
target_link_libraries(lob_tests PRIVATE lob GTest::gtest_main Threads::Threads)
# PRE_TEST: discovery runs under ctest (and its environment), not at build time,
# so a TSan build links even where TSan needs ASLR disabled (setarch -R).
gtest_discover_tests(lob_tests DISCOVERY_MODE PRE_TEST)
