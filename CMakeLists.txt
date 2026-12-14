cmake_minimum_required(VERSION 3.20)
project(minidb VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(minidb_lib STATIC
    src/types.cpp
    src/storage/page.cpp
    src/storage/pager.cpp
    src/storage/btree.cpp
    src/catalog/schema.cpp
    src/sql/tokenizer.cpp
    src/sql/parser.cpp
    src/engine/executor.cpp
    src/database.cpp
)

target_include_directories(minidb_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(minidb_lib PRIVATE -Wall -Wextra -Wpedantic)

add_executable(minidb src/main.cpp)
target_link_libraries(minidb PRIVATE minidb_lib)
target_compile_options(minidb PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()

add_executable(minidb_unit_tests tests/unit_tests.cpp)
target_link_libraries(minidb_unit_tests PRIVATE minidb_lib)
target_compile_options(minidb_unit_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME unit_tests COMMAND minidb_unit_tests)

add_executable(minidb_advanced_tests tests/advanced_tests.cpp)
target_link_libraries(minidb_advanced_tests PRIVATE minidb_lib)
target_compile_options(minidb_advanced_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME advanced_tests COMMAND minidb_advanced_tests)
