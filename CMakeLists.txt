cmake_minimum_required(VERSION 3.20)
project(Scrolls VERSION 0.0.1 LANGUAGES C CXX)
if(WIN32)
  enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------- toolchain flags (ADR-0001, ADR-0021)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/utf-8 $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
  add_compile_options($<$<CONFIG:Release>:/O2> /sdl /guard:cf)
  add_link_options(/DYNAMICBASE /NXCOMPAT /guard:cf /MANIFEST:NO /OPT:REF /OPT:ICF)
  set(SC_STRICT /GR- /D_HAS_EXCEPTIONS=0)
  set(SC_WARN /W4)
  set(SC_QUIET /W0)
else()
  add_compile_options($<$<CONFIG:Release>:-O2>)
  set(SC_STRICT $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
  set(SC_WARN -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type -Wno-maybe-uninitialized)
  set(SC_QUIET -w)
  if(WIN32)
    add_compile_options(-municode)
    add_link_options(-static -static-libgcc -static-libstdc++ -municode -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va)
    add_link_options($<$<CONFIG:Release>:-s>)
  endif()
endif()

if(WIN32)
  add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

# ---------------------------------------------------------------- third party (ADR-0001)
add_library(miniz STATIC third_party/miniz/miniz.c)
target_include_directories(miniz PUBLIC third_party/miniz)
target_compile_options(miniz PRIVATE ${SC_QUIET})

add_library(pugixml STATIC third_party/pugixml/pugixml.cpp)
target_include_directories(pugixml PUBLIC third_party/pugixml)
target_compile_definitions(pugixml PUBLIC PUGIXML_NO_EXCEPTIONS)
target_compile_options(pugixml PRIVATE ${SC_STRICT} ${SC_QUIET})

add_library(md4c STATIC third_party/md4c/md4c.c)
target_include_directories(md4c PUBLIC third_party/md4c)
target_compile_options(md4c PRIVATE ${SC_QUIET})

# Hunspell keeps its own C++ exceptions and RTTI settings (ADR-0001: separate static library).
file(GLOB SC_HUNSPELL_SOURCES CONFIGURE_DEPENDS third_party/hunspell/*.cxx)
add_library(hunspell STATIC ${SC_HUNSPELL_SOURCES})
target_include_directories(hunspell PUBLIC third_party/hunspell)
target_compile_definitions(hunspell PUBLIC HUNSPELL_STATIC)
target_compile_options(hunspell PRIVATE ${SC_QUIET})

# ---------------------------------------------------------------- portable core (no Windows headers; tests also on Linux)
file(GLOB SC_CORE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/doc/*.cpp src/formats/*.cpp)
add_library(sccore STATIC ${SC_CORE_SOURCES})
target_include_directories(sccore PUBLIC src)
target_compile_options(sccore PRIVATE ${SC_STRICT} ${SC_WARN})
target_link_libraries(sccore PUBLIC miniz pugixml md4c hunspell)

if(WIN32)
  # SQLite3 Multiple Ciphers, used without a key (ADR-0016)
  add_library(sqlite3mc STATIC third_party/sqlite3mc/sqlite3mc_amalgamation.c)
  target_include_directories(sqlite3mc PUBLIC third_party/sqlite3mc)
  target_compile_definitions(sqlite3mc PUBLIC
    SQLITE_THREADSAFE=2 SQLITE_DQS=0 SQLITE_DEFAULT_FOREIGN_KEYS=1 SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_OMIT_DEPRECATED SQLITE_OMIT_SHARED_CACHE SQLITE_ENABLE_FTS5 SQLITE_TEMP_STORE=3
    SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_LIKE_DOESNT_MATCH_BLOBS SQLITE_DEFAULT_WAL_SYNCHRONOUS=2)
  target_compile_options(sqlite3mc PRIVATE ${SC_QUIET})

  # Windows services and storage
  file(GLOB SC_WIN_SOURCES CONFIGURE_DEPENDS src/storage/*.cpp src/services/*.cpp)
  add_library(scwin STATIC ${SC_WIN_SOURCES})
  target_include_directories(scwin PUBLIC src)
  target_compile_options(scwin PRIVATE ${SC_STRICT} ${SC_WARN})
  target_link_libraries(scwin PUBLIC sccore sqlite3mc ole32 shell32 shlwapi advapi32 propsys)

  # application
  # fonts and dictionaries compressed into RCDATA (ADR-0014, ADR-0015)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/gen_assets.py ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}
                  RESULT_VARIABLE SC_ASSETS_RESULT)
  if(NOT SC_ASSETS_RESULT EQUAL 0)
    message(FATAL_ERROR "tools/gen_assets.py failed")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/assets/fonts/manifest.json ${CMAKE_SOURCE_DIR}/tools/gen_assets.py)

  file(GLOB SC_APP_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp src/app/*.cpp src/editor/*.cpp)
  add_executable(Scrolls WIN32 ${SC_APP_SOURCES} src/resources/scrolls.rc ${CMAKE_BINARY_DIR}/assets/assets.rc)
  target_include_directories(Scrolls PRIVATE ${CMAKE_BINARY_DIR}/assets)
  target_compile_options(Scrolls PRIVATE ${SC_STRICT} ${SC_WARN})
  target_link_libraries(Scrolls PRIVATE scwin
    d2d1 dwrite d3d11 dxgi dwmapi uxtheme shcore imm32 ole32 oleaut32 shell32 shlwapi comdlg32
    windowscodecs user32 gdi32 uuid prntvpt)
endif()

# ---------------------------------------------------------------- tests (ADR-0022)
file(GLOB SC_TEST_SOURCES CONFIGURE_DEPENDS tests/test_*.cpp)
add_executable(scrolls_tests tests/main.cpp ${SC_TEST_SOURCES})
target_include_directories(scrolls_tests PRIVATE tests)
target_compile_definitions(scrolls_tests PRIVATE SC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(scrolls_tests PRIVATE ${SC_STRICT})
target_link_libraries(scrolls_tests PRIVATE sccore)

# ---------------------------------------------------------------- offline guarantee (ADR-0019)
if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
  add_executable(check_imports tools/check_imports.cpp)
  add_custom_command(TARGET Scrolls POST_BUILD COMMAND check_imports $<TARGET_FILE:Scrolls>)
endif()
