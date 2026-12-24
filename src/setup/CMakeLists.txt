embed_files(${CMAKE_BINARY_DIR}/setup_files.rc "PROGRAM=${CMAKE_BINARY_DIR}/HowlBrowser.exe")
set_source_files_properties(${CMAKE_BINARY_DIR}/setup_files.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/HowlBrowser.exe)
# The resource compiler does not report what a script includes.
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/setup.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/resources/howl.ico;${CMAKE_SOURCE_DIR}/resources/app.manifest")
add_executable(HowlBrowserSetup WIN32 setup.cpp install.cpp ${CMAKE_SOURCE_DIR}/resources/setup.rc ${CMAKE_BINARY_DIR}/setup_files.rc)
add_dependencies(HowlBrowserSetup HowlBrowser)
target_link_libraries(HowlBrowserSetup PRIVATE core webview2_sdk
  dwmapi comctl32 propsys ole32 shell32 user32 gdi32 advapi32 version)
target_link_options(HowlBrowserSetup PRIVATE /MANIFEST:NO)
set_target_properties(HowlBrowserSetup PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
