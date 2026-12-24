include(FetchContent)

FetchContent_Declare(webview2
  URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4078.44/microsoft.web.webview2.1.0.4078.44.nupkg
  URL_HASH SHA256=dc4d1d9168df26b830398303e50210b6e1729f6ce5a7ac69d2c766852f489962
  DOWNLOAD_NAME webview2.zip)
FetchContent_Declare(sqlite
  URL https://sqlite.org/2026/sqlite-amalgamation-3550000.zip
  URL_HASH SHA3_256=d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214)
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp
  URL_HASH SHA256=aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63
  DOWNLOAD_NO_EXTRACT TRUE)
FetchContent_Declare(doctest_header
  URL https://raw.githubusercontent.com/doctest/doctest/v2.5.3/doctest/doctest.h
  URL_HASH SHA256=cfd518a3ef90f67e1f3ba514df23fb3627437de1a2feeba78cf5062a40021421
  DOWNLOAD_NO_EXTRACT TRUE)
# 1.0.22 on purpose: 1.0.23 was three days old when this was added. The archive's minisign
# signature was checked against the key published on doc.libsodium.org before pinning the hash.
FetchContent_Declare(libsodium
  URL https://github.com/jedisct1/libsodium/releases/download/1.0.22-RELEASE/libsodium-1.0.22.tar.gz
  URL_HASH SHA256=adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349)
FetchContent_MakeAvailable(webview2 sqlite json doctest_header libsodium)

add_library(webview2_sdk INTERFACE)
target_include_directories(webview2_sdk SYSTEM INTERFACE ${webview2_SOURCE_DIR}/build/native/include)
target_link_libraries(webview2_sdk INTERFACE ${webview2_SOURCE_DIR}/build/native/x64/WebView2LoaderStatic.lib)

add_library(sqlite STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite SYSTEM PUBLIC ${sqlite_SOURCE_DIR})
target_compile_definitions(sqlite PRIVATE SQLITE_DQS=0 SQLITE_OMIT_DEPRECATED SQLITE_OMIT_LOAD_EXTENSION
                           SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_LIKE_DOESNT_MATCH_BLOBS)
target_compile_options(sqlite PRIVATE /W0)

# Built from source with the settings of libsodium's own Visual Studio project.
file(GLOB_RECURSE sodium_sources ${libsodium_SOURCE_DIR}/src/libsodium/*.c)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/sodium/sodium)
file(COPY_FILE ${libsodium_SOURCE_DIR}/builds/msvc/version.h ${CMAKE_BINARY_DIR}/sodium/sodium/version.h ONLY_IF_DIFFERENT)
add_library(sodium STATIC ${sodium_sources})
target_include_directories(sodium SYSTEM PUBLIC ${CMAKE_BINARY_DIR}/sodium ${libsodium_SOURCE_DIR}/src/libsodium/include
                           ${libsodium_SOURCE_DIR}/src/libsodium/include/sodium)
target_include_directories(sodium PRIVATE ${CMAKE_BINARY_DIR}/sodium/sodium ${libsodium_SOURCE_DIR}/src/libsodium/include/sodium)
target_compile_definitions(sodium PUBLIC SODIUM_STATIC PRIVATE inline=__inline NATIVE_LITTLE_ENDIAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(sodium PRIVATE /W0)
# Whole-program optimization could undo what this code does to take constant time.
set_target_properties(sodium PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)

# Both headers are included as <name/header>.
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/include/nlohmann)
file(COPY_FILE ${json_SOURCE_DIR}/json.hpp ${CMAKE_BINARY_DIR}/include/nlohmann/json.hpp ONLY_IF_DIFFERENT)
file(COPY_FILE ${doctest_header_SOURCE_DIR}/doctest.h ${CMAKE_BINARY_DIR}/include/doctest.h ONLY_IF_DIFFERENT)
add_library(nlohmann_json INTERFACE)
target_include_directories(nlohmann_json SYSTEM INTERFACE ${CMAKE_BINARY_DIR}/include)
add_library(doctest INTERFACE)
target_include_directories(doctest SYSTEM INTERFACE ${CMAKE_BINARY_DIR}/include)
