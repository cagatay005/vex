add_library(vex_core STATIC
  io/mapped_file.cpp
  io/file_pattern.cpp
  io/file_reader.cpp
  io/standard_input.cpp
  simd/newline_scalar.cpp
  simd/newline_sse2.cpp
  simd/newline_avx2.cpp
  simd/dispatch.cpp
  query/lexer.cpp
  query/error.cpp
  query/ast.cpp
  query/parser.cpp
  json/extract.cpp
  csv/csv.cpp
  json/scan_avx2.cpp
  exec/value.cpp
  exec/pattern.cpp
  exec/planner.cpp
  exec/eval.cpp
  exec/aggregate.cpp
  exec/group_table.cpp
  exec/distinct_set.cpp
  exec/row_engine.cpp
  exec/executor.cpp
  exec/output.cpp
  simd/memmem.cpp
  simd/memmem_avx2.cpp
  regex/parser.cpp
  regex/nfa.cpp
  regex/dfa.cpp
  regex/literal.cpp
  regex/regex.cpp
  jit/x64_emitter.cpp
  jit/exec_memory.cpp
  regex/jit.cpp
  exec/vector_kernels.cpp
  exec/vector_kernels_avx2.cpp
  exec/vector_engine.cpp
  exec/line_filter.cpp
  exec/schema.cpp
  exec/top_rows.cpp
  exec/text.cpp
)
target_include_directories(vex_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
find_package(Threads REQUIRED)
target_link_libraries(vex_core PUBLIC Threads::Threads PRIVATE vex_warnings)

# Only the AVX2 kernels get AVX2 codegen; the rest stays baseline x86-64 and
# the right kernel is chosen at run time.
set(VEX_AVX2_SOURCES
  simd/newline_avx2.cpp
  simd/memmem_avx2.cpp
  json/scan_avx2.cpp
  exec/vector_kernels_avx2.cpp)
if(MSVC)
  set_source_files_properties(${VEX_AVX2_SOURCES} PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
else()
  set_source_files_properties(${VEX_AVX2_SOURCES} PROPERTIES COMPILE_OPTIONS "-mavx2;-mpopcnt;-mbmi")
endif()

add_executable(vex cli/main.cpp)
target_link_libraries(vex PRIVATE vex_core vex_warnings)
target_compile_definitions(vex PRIVATE VEX_VERSION="${PROJECT_VERSION}")
if(WIN32)
  target_link_libraries(vex PRIVATE shell32)
endif()
