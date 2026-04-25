add_executable(vex_tests
  test_main.cpp
  test_harness.cpp
)
target_link_libraries(vex_tests PRIVATE vex_warnings)
add_test(NAME vex_tests COMMAND vex_tests)
