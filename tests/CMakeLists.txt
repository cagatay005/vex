add_executable(vex_tests
  test_main.cpp
  test_harness.cpp
  test_mapped_file.cpp
  test_newline.cpp
  test_lines.cpp
  test_lexer.cpp
  test_parser.cpp
  test_json.cpp
  test_exec.cpp
  test_output.cpp
  test_regex.cpp
  test_jit.cpp
  test_engines.cpp
  test_aggregate.cpp
  test_binary.cpp
)
target_link_libraries(vex_tests PRIVATE vex_core vex_warnings)
add_test(NAME vex_tests COMMAND vex_tests)

# CLI smoke tests
add_test(NAME cli_count COMMAND vex count ${CMAKE_CURRENT_SOURCE_DIR}/data/sample.jsonl)
set_tests_properties(cli_count PROPERTIES PASS_REGULAR_EXPRESSION "^5 ")

add_test(NAME cli_count_missing_file COMMAND vex count /nonexistent/vex.jsonl)
set_tests_properties(cli_count_missing_file PROPERTIES WILL_FAIL TRUE)
