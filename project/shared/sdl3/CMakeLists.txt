cmake_minimum_required(VERSION 3.24)
project(BoxedwineSDL3 LANGUAGES C CXX)

get_filename_component(repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(pin_file "${repo}/resources/sdl3.lock.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pin_file}")
file(READ "${pin_file}" pin)
string(JSON url GET "${pin}" source url)
string(JSON sha256 GET "${pin}" source sha256)

if(MSVC)
    # Match the runtime used by BoxedWine.vcxproj (/MT and /MTd).
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)
set(BOXEDWINE_SDL3_ARCHIVE "" CACHE FILEPATH "Use a local copy of the pinned SDL source archive")
if(BOXEDWINE_SDL3_ARCHIVE)
    set(url "${BOXEDWINE_SDL3_ARCHIVE}")
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # SDL 3.4 disables XTest initialization at runtime. Older Linux build
    # hosts may have all other X11 development packages without libxtst-dev.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(XTST QUIET xtst)
    if(NOT XTST_FOUND)
        set(SDL_X11_XTEST OFF)
    endif()
endif()
set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_TESTS OFF)
set(SDL_INSTALL ON)
FetchContent_Declare(SDL3 URL "${url}" URL_HASH "SHA256=${sha256}" TLS_VERIFY ON)
FetchContent_MakeAvailable(SDL3)

option(BOXEDWINE_SDL3_TESTS "Build the Boxedwine SDL3 regression tests" OFF)
if(BOXEDWINE_SDL3_TESTS)
    enable_testing()
    add_executable(SDLCallbackTest
        "${repo}/tools/testing/opengl/SDLCallbackTest.cpp"
        "${repo}/platform/sdl/knativethread.cpp"
        "${repo}/platform/sdl/sdlcallback.cpp"
        "${repo}/source/util/synchronization.cpp"
        "${repo}/source/util/bstring.cpp")
    target_compile_features(SDLCallbackTest PRIVATE cxx_std_20)
    target_compile_definitions(SDLCallbackTest PRIVATE BOXEDWINE_MULTI_THREADED)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_compile_definitions(SDLCallbackTest PRIVATE BOXEDWINE_64)
    endif()
    target_include_directories(SDLCallbackTest PRIVATE
        "${repo}" "${repo}/include" "${repo}/lib/asmjit" "${repo}/lib/simde" "${repo}/lib/zlib")
    target_link_libraries(SDLCallbackTest PRIVATE SDL3::SDL3-static)
    if(MSVC)
        target_compile_definitions(SDLCallbackTest PRIVATE BOXEDWINE_MSVC _CRT_SECURE_NO_WARNINGS)
        target_compile_options(SDLCallbackTest PRIVATE /Gy /bigobj)
        target_link_options(SDLCallbackTest PRIVATE /OPT:REF /INCREMENTAL:NO)
    else()
        target_compile_options(SDLCallbackTest PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(SDLCallbackTest PRIVATE -Wl,--gc-sections)
    endif()
    add_test(NAME SDLCallbackTest COMMAND SDLCallbackTest)
    set_tests_properties(SDLCallbackTest PROPERTIES TIMEOUT 20)
endif()
