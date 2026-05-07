add_library(vex_core STATIC
  io/mapped_file.cpp
  simd/newline_scalar.cpp
  simd/newline_sse2.cpp
)
target_include_directories(vex_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(vex_core PRIVATE vex_warnings)

add_executable(vex cli/main.cpp)
target_link_libraries(vex PRIVATE vex_core vex_warnings)
