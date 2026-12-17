cmake_minimum_required(VERSION 3.10)
project(ProTracker41Native C CXX)

# MinGW's windres cannot handle -I paths that contain spaces (this project lives in
# "...\Protracker 4.1\..."). pt4_resource.rc only references files next to itself, so the
# include directories are simply not passed to the resource compiler.
if(MINGW)
    enable_language(RC)
    set(CMAKE_RC_COMPILE_OBJECT "<CMAKE_RC_COMPILER> -O coff <DEFINES> <FLAGS> <SOURCE> <OBJECT>")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/include
)

# libpt4 is the Amiga ProTracker 4.1 replayer (zlib license). This copy carries the host
# extensions (note events + per-voice tap) used for VSTi / VST FX; the original stays untouched
# in ../protracker4-main/libpt4.
set(LIBPT4_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/load.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/replay.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/voice.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/api.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/tables.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libpt4/src/float.c
)

set(PROTRACKER_SOURCES
    main.cpp
    pt4_types.cpp
    pt4_graphics.cpp
    pt4_audio.cpp
    pt4_tracker.cpp
    pt4_ui.cpp
    pt4_optpages.cpp
    pt4_setup.cpp
    pt4_sampleops.cpp
    pt4_vst.cpp
    pt4_dsp_fx.cpp
    pt4_dsp_synth.cpp
    pt4_dsp_sf2.cpp
    pt4_formats.cpp
    pt4_modformats.cpp
    pt4_xsong.cpp
    pt4_xmixer.cpp
    pt4_plughost.cpp
    pt4_resource.rc
)

add_executable(ProTracker41_Native WIN32
    ${PROTRACKER_SOURCES}
    ${LIBPT4_SOURCES}
)

target_link_libraries(ProTracker41_Native PRIVATE
    winmm
    user32
    gdi32
    shell32
    comdlg32
    ole32
    advapi32
    winhttp
)

if(MSVC)
    target_compile_options(ProTracker41_Native PRIVATE /W3 /O2 /EHsc /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS)
    target_link_options(ProTracker41_Native PRIVATE /STACK:8388608)
endif()

# 32-bit VST2 plugins run in pt4-pluginserver32.exe (built with a 32-bit MinGW, see build_all.bat;
# a prebuilt copy sits in pluginserver/). It has to sit next to ProTracker41_Native.exe.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/pluginserver/pt4-pluginserver32.exe")
    add_custom_command(TARGET ProTracker41_Native POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/pluginserver/pt4-pluginserver32.exe"
                $<TARGET_FILE_DIR:ProTracker41_Native>)
endif()
