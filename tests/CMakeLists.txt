add_executable(vex_tests
  test_main.cpp
  test_harness.cpp
  test_mapped_file.cpp
  test_newline.cpp
  test_lines.cpp
  test_encoding.cpp
  test_file_pattern.cpp
  test_pipe.cpp
  test_csv.cpp
  test_disk.cpp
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
  test_bigint.cpp
)
target_link_libraries(vex_tests PRIVATE vex_core vex_warnings)
add_test(NAME vex_tests COMMAND vex_tests)

# CLI smoke tests
add_test(NAME cli_count COMMAND vex count ${CMAKE_CURRENT_SOURCE_DIR}/data/sample.jsonl)
set_tests_properties(cli_count PROPERTIES PASS_REGULAR_EXPRESSION "^5 ")

add_test(NAME cli_count_missing_file COMMAND vex count /nonexistent/vex.jsonl)
set_tests_properties(cli_count_missing_file PROPERTIES WILL_FAIL TRUE)

set(VEX_SAMPLE ${CMAKE_CURRENT_SOURCE_DIR}/data/sample.jsonl)

add_test(NAME cli_query_csv COMMAND vex -o csv
  "SELECT service, COUNT(*) AS n FROM '${VEX_SAMPLE}' WHERE level = 'ERROR' GROUP BY service ORDER BY service")
set_tests_properties(cli_query_csv PROPERTIES PASS_REGULAR_EXPRESSION "^service,n\nauth,1\nbilling,1\n$")

add_test(NAME cli_query_regex COMMAND vex -o jsonl
  "SELECT msg FROM '${VEX_SAMPLE}' WHERE msg =~ 'ERR_[0-9]+ (connection )?(timeout|reset)' LIMIT 1")
set_tests_properties(cli_query_regex PROPERTIES PASS_REGULAR_EXPRESSION "^\\{\"msg\":\"ERR_502 connection reset\"\\}\n$")

add_test(NAME cli_query_syntax_error COMMAND vex "SELECT a FORM 'x.jsonl'")
set_tests_properties(cli_query_syntax_error PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_query_syntax_caret COMMAND vex "SELECT a FORM 'x.jsonl'")
set_tests_properties(cli_query_syntax_caret PROPERTIES PASS_REGULAR_EXPRESSION "expected FROM")

add_test(NAME cli_explain_jit COMMAND vex explain "SELECT COUNT(*) FROM 'a.jsonl' WHERE msg =~ 'ERR_[0-9]+'")
set_tests_properties(cli_explain_jit PROPERTIES PASS_REGULAR_EXPRESSION "jit\\(")

add_test(NAME cli_missing_file COMMAND vex "SELECT COUNT(*) FROM '/nonexistent/x.jsonl'")
set_tests_properties(cli_missing_file PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli_utf16_error COMMAND vex -o csv "SELECT COUNT(*) FROM '${CMAKE_CURRENT_SOURCE_DIR}/data/utf16.jsonl'")
set_tests_properties(cli_utf16_error PROPERTIES PASS_REGULAR_EXPRESSION "^vex: .*is UTF-16 text")

add_test(NAME cli_count_utf16_error COMMAND vex count ${CMAKE_CURRENT_SOURCE_DIR}/data/utf16.jsonl)
set_tests_properties(cli_count_utf16_error PROPERTIES PASS_REGULAR_EXPRESSION "^vex: .*is UTF-16 text")

add_test(NAME cli_file_pattern COMMAND vex -o csv "SELECT COUNT(*) FROM '${CMAKE_CURRENT_SOURCE_DIR}/data/s*.jsonl'")
set_tests_properties(cli_file_pattern PROPERTIES PASS_REGULAR_EXPRESSION "^COUNT\\(\\*\\)\n5\n$")

add_test(NAME cli_file_pattern_no_match COMMAND vex "SELECT COUNT(*) FROM '${CMAKE_CURRENT_SOURCE_DIR}/data/*.nope'")
set_tests_properties(cli_file_pattern_no_match PROPERTIES PASS_REGULAR_EXPRESSION "^vex: no files match")

add_test(NAME cli_csv COMMAND vex -o csv "SELECT service, COUNT(*) AS n FROM '${CMAKE_CURRENT_SOURCE_DIR}/data/sample.csv' GROUP BY service")
set_tests_properties(cli_csv PROPERTIES PASS_REGULAR_EXPRESSION "^service,n\nauth,2\nbilling,1\n$")

# Both ways of reading files, whatever the default of the system is.
foreach(io mmap read)
  add_test(NAME cli_io_${io} COMMAND vex -o csv "SELECT service, COUNT(*) AS n FROM '${VEX_SAMPLE}' WHERE level = 'ERROR' GROUP BY service ORDER BY service")
  add_test(NAME cli_io_${io}_count COMMAND vex count ${VEX_SAMPLE})
  set_tests_properties(cli_io_${io} PROPERTIES ENVIRONMENT "VEX_IO=${io}" PASS_REGULAR_EXPRESSION "^service,n\nauth,1\nbilling,1\n$")
  set_tests_properties(cli_io_${io}_count PROPERTIES ENVIRONMENT "VEX_IO=${io}" PASS_REGULAR_EXPRESSION "^5 ")
endforeach()

if(NOT WIN32)
  add_test(NAME cli_stdin COMMAND sh -c "cat '${VEX_SAMPLE}' | $<TARGET_FILE:vex> -o csv \"SELECT COUNT(*) FROM '-' WHERE level = 'ERROR'\"")
  set_tests_properties(cli_stdin PROPERTIES PASS_REGULAR_EXPRESSION "^COUNT\\(\\*\\)\n2\n$")
  # A row must appear while the producer is still running, and LIMIT must end vex
  # although the producer keeps the pipe open.
  add_test(NAME cli_stdin_live COMMAND sh -c "(cat '${VEX_SAMPLE}'; sleep 20 2>/dev/null &) | $<TARGET_FILE:vex> -o jsonl \"SELECT service FROM '-' LIMIT 1\"")
  set_tests_properties(cli_stdin_live PROPERTIES PASS_REGULAR_EXPRESSION "service" TIMEOUT 15)
  add_test(NAME cli_csv_stdin COMMAND sh -c "cat '${CMAKE_CURRENT_SOURCE_DIR}/data/sample.csv' | $<TARGET_FILE:vex> -o jsonl \"SELECT * FROM '-' FORMAT csv WHERE msg CONTAINS ';'\"")
  set_tests_properties(cli_csv_stdin PROPERTIES PASS_REGULAR_EXPRESSION "^{\"service\":\"auth\",\"level\":\"ERROR\",\"msg\":\"a;b\"}\n$")
  add_test(NAME cli_count_stdin COMMAND sh -c "cat '${VEX_SAMPLE}' | $<TARGET_FILE:vex> count -")
  set_tests_properties(cli_count_stdin PROPERTIES PASS_REGULAR_EXPRESSION "^5 -\n$")
endif()

# A full disk must not end in exit code 0 with a truncated result.
if(EXISTS /dev/full)
  add_test(NAME cli_write_error COMMAND sh -c "$<TARGET_FILE:vex> -o csv \"SELECT * FROM '${VEX_SAMPLE}'\" > /dev/full")
  set_tests_properties(cli_write_error PROPERTIES WILL_FAIL TRUE)
  add_test(NAME cli_write_error_message COMMAND sh -c "$<TARGET_FILE:vex> count '${VEX_SAMPLE}' > /dev/full")
  set_tests_properties(cli_write_error_message PROPERTIES PASS_REGULAR_EXPRESSION "error writing output")
endif()
