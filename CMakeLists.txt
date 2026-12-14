cmake_minimum_required(VERSION 4.1.2)
project(Scheme_Pro LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Subtask 0 — build configuration
#
# Three targets are required by the assignment:
#   UTILITY    static library: Exception.cpp, Frame.cpp, Datum.cpp   (no deps)
#   SCHEME_LIB static library: Reader/Analyzer/Evaluator/Expander    (-> UTILITY)
#   SCHEME_INT executable    : main.cpp                              (-> SCHEME_LIB)
# plus the OJ driver `code`, built from src/oj_main.cpp and placed in the
# repository root so the grader can run ./code.
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra)
endif()

# ---- UTILITY: data representation + compile/runtime frames + exceptions ----
add_library(UTILITY
    src/Exception.cpp
    src/Frame.cpp
    src/Datum.cpp
)
# PUBLIC: every consumer of UTILITY (SCHEME_LIB, SCHEME_INT, code) inherits
# this include directory, so nobody needs to repeat it.
target_include_directories(UTILITY PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# ---- SCHEME_LIB: the four interpreter stages ----
add_library(SCHEME_LIB
    src/Reader.cpp
    src/Analyzer.cpp
    src/Evaluator.cpp
    src/Expander.cpp
)
# PUBLIC keeps the include dir / UTILITY linkage visible to SCHEME_INT & code.
target_link_libraries(SCHEME_LIB PUBLIC UTILITY)

# ---- SCHEME_INT: interactive REPL ----
add_executable(SCHEME_INT src/main.cpp)
target_link_libraries(SCHEME_INT PRIVATE SCHEME_LIB)

# ---- code: non-interactive OJ driver, must live in the repository root ----
add_executable(code src/oj_main.cpp)
target_link_libraries(code PRIVATE SCHEME_LIB)
set_target_properties(code PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_SOURCE_DIR}
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_SOURCE_DIR}
)
