cmake_minimum_required(VERSION 3.24)
project(HowlBrowser VERSION 1.4.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redistributable needed

set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

include(cmake/dependencies.cmake)
include(cmake/embed.cmake)

add_compile_definitions(UNICODE _UNICODE NOMINMAX HOWL_VERSION="${PROJECT_VERSION}"
  HOWL_VERSION_NUMBERS=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0)

# ---- Core: everything that does not need a window or an engine

add_library(core STATIC
  src/core/address.cpp src/core/bookmark_file.cpp src/core/database.cpp src/core/filter.cpp src/core/login_file.cpp src/core/passwords.cpp
  src/core/secret.cpp src/core/session.cpp src/core/settings.cpp src/core/storage.cpp src/core/suffix.cpp
  src/core/text.cpp src/core/update.cpp src/core/vault.cpp)
target_include_directories(core PUBLIC src)
target_compile_options(core PUBLIC /utf-8 /W4 /permissive- /EHsc)
target_link_libraries(core PUBLIC sqlite sodium nlohmann_json normaliz bcrypt)

# ---- Tests

# Symbols for crash dumps; the program itself does not change.
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zi>)
# PDBALTPATH keeps the folder it was built in out of the program.
add_link_options(/DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:%_PDB%)

enable_testing()
add_executable(tests tests/tests.cpp tests/vault_tests.cpp)
target_compile_definitions(tests PRIVATE LISTS_DIR="${CMAKE_SOURCE_DIR}/resources/lists")
target_link_libraries(tests PRIVATE core doctest dbghelp)
add_test(NAME core COMMAND tests)

add_subdirectory(src/app)
add_subdirectory(src/setup)
