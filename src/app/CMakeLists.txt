# ---- UI: TypeScript in, plain scripts out

find_program(NPM npm.cmd REQUIRED)
set(ui ${CMAKE_SOURCE_DIR}/ui)
set(ui_modules protocol dom bridge icons engines sketch ui tabs offer update address findbar bookmarksbar pages snow newtab settings history import bookmarks passwords secrets agent problem overlay menus panels)
set(ui_static index.html overlay.html base.css ui.css pages.css overlay.css)
set(ui_sources "")
set(ui_outputs "")
set(files "")
foreach(m ${ui_modules})
  list(APPEND ui_sources ${ui}/src/${m}.ts)
  list(APPEND ui_outputs ${CMAKE_BINARY_DIR}/ui/${m}.js)
  list(APPEND files "${m}.js=${CMAKE_BINARY_DIR}/ui/${m}.js")
endforeach()
foreach(s ${ui_static})
  list(APPEND files "${s}=${ui}/static/${s}")
endforeach()

add_custom_command(
  OUTPUT ${ui}/node_modules/.package-lock.json
  COMMAND ${NPM} ci --no-audit --no-fund --loglevel=error
  WORKING_DIRECTORY ${ui}
  DEPENDS ${ui}/package.json ${ui}/package-lock.json
  COMMENT "Installing the TypeScript compiler" VERBATIM)
add_custom_command(
  OUTPUT ${ui_outputs}
  COMMAND ${NPM} exec --offline -- tsc -p ${ui} --outDir ${CMAKE_BINARY_DIR}/ui
  WORKING_DIRECTORY ${ui}
  DEPENDS ${ui_sources} ${ui}/tsconfig.json ${ui}/node_modules/.package-lock.json
  COMMENT "Compiling the UI" VERBATIM)

# ---- Browser

set(lists easylist.txt easyprivacy.txt public_suffix_list.dat eff_large_wordlist.txt)
set(list_paths "")
foreach(l ${lists})
  list(APPEND files "${l}=${CMAKE_SOURCE_DIR}/resources/lists/${l}")
  list(APPEND list_paths ${CMAKE_SOURCE_DIR}/resources/lists/${l})
endforeach()
foreach(a howl howl-small duckduckgo brave startpage google bing)
  string(REPLACE "-" "_" name ${a})  # resource names cannot hold a hyphen
  list(APPEND files "${name}.png=${CMAKE_SOURCE_DIR}/resources/art/${a}.png")
  list(APPEND list_paths ${CMAKE_SOURCE_DIR}/resources/art/${a}.png)
endforeach()
embed_files(${CMAKE_BINARY_DIR}/ui_files.rc ${files})
list(TRANSFORM ui_static PREPEND ${ui}/static/ OUTPUT_VARIABLE static_paths)
set_source_files_properties(${CMAKE_BINARY_DIR}/ui_files.rc PROPERTIES OBJECT_DEPENDS "${ui_outputs};${static_paths};${list_paths}")

# The resource compiler does not report what a script includes.
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/app.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/resources/howl.ico;${CMAKE_SOURCE_DIR}/resources/app.manifest")
add_executable(HowlBrowser WIN32
  main.cpp app.cpp bookmark_import.cpp file_dialog.cpp window.cpp window_messages.cpp tab.cpp downloads.cpp
  hello.cpp net.cpp page_agent.cpp passwords.cpp password_files.cpp password_dialog.cpp ui_view.cpp resources.cpp
  ${CMAKE_SOURCE_DIR}/src/setup/install.cpp
  ${CMAKE_SOURCE_DIR}/resources/app.rc ${CMAKE_BINARY_DIR}/ui_files.rc)
# WebView2 ignores WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS in programs that run as administrator, so
# the end-to-end tests have a build of their own that reads HOWL_TEST_ARGUMENTS. Never ship it.
option(HOWL_TESTING "Let the end-to-end tests connect to the engine" OFF)
if(HOWL_TESTING)
  target_compile_definitions(HowlBrowser PRIVATE HOWL_TESTING)
endif()
target_compile_options(HowlBrowser PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/bigobj>)
target_link_libraries(HowlBrowser PRIVATE core webview2_sdk
  dcomp dwmapi shlwapi uiautomationcore winhttp wtsapi32 bcrypt runtimeobject comctl32 propsys ole32 oleaut32 shell32 user32 gdi32 advapi32 version)
target_link_options(HowlBrowser PRIVATE /MANIFEST:NO)
set_target_properties(HowlBrowser PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
