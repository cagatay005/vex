add_executable(vex_tests
  test_main.cpp
  test_harness.cpp
  test_mapped_file.cpp
  test_newline.cpp
  test_lines.cpp
)
target_link_libraries(vex_tests PRIVATE vex_core vex_warnings)
add_test(NAME vex_tests COMMAND vex_tests)
