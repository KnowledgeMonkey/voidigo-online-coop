cmake_minimum_required(VERSION 3.20)
project(VoidigoOnlineCoop LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Use the Win32 target. Voidigo's Steamworks DLL is x86.")
endif()

add_executable(voidigo-steam-check src/steam_check.cpp)
target_compile_features(voidigo-steam-check PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(voidigo-steam-check PRIVATE /W4 /permissive-)
    set_property(TARGET voidigo-steam-check PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
