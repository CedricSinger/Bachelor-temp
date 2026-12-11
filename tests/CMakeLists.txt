# tests: Unit- und Korrektheitstests
add_executable(sr_tests
    test_main.cpp
    test_core_basics.cpp
    test_prep.cpp
    test_core_dataset.cpp
    test_query_infra.cpp
    test_sequenced.cpp
)
target_link_libraries(sr_tests PRIVATE sr_core sr_prep)
add_test(NAME sr_tests COMMAND sr_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
