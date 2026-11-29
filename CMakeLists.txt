# Rogue (Epyx / A.I. Design, DOS, 1985), statically recompiled.
#
# Run `py tools/lift.py` first (your own ROGUE.EXE in game/); the lifted C goes
# to work/rogue/gen and is never committed. Needs pcrecomp (main).
#
#   cmake -B build -A Win32 -DPCRECOMP_HOME=../pcrecomp        (Windows, MSVC)
#   cmake -B build -DCMAKE_BUILD_TYPE=Release                   (Linux, macOS: SDL2)
#   bash tools/build3ds.sh                                      (Nintendo 3DS: devkitARM)
cmake_minimum_required(VERSION 3.20)
project(rogue C)
set(CMAKE_C_STANDARD 11)

set(PCRECOMP_HOME "$ENV{PCRECOMP_HOME}" CACHE PATH "pcrecomp checkout")
if(NOT PCRECOMP_HOME)
    foreach(cand ../pcrecomp ../pcrecomp-main)
        if(EXISTS "${CMAKE_SOURCE_DIR}/${cand}/runtime/recomp16/cpu.h")
            get_filename_component(PCRECOMP_HOME "${CMAKE_SOURCE_DIR}/${cand}" ABSOLUTE)
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${PCRECOMP_HOME}/runtime/recomp16/cpu.h")
    message(FATAL_ERROR "pcrecomp not found: set PCRECOMP_HOME to a checkout of https://github.com/sp00nznet/pcrecomp")
endif()

set(GEN "${CMAKE_SOURCE_DIR}/work/rogue/gen")
if(NOT EXISTS "${GEN}/recomp_dispatch.c")
    message(FATAL_ERROR "no lifted code in work/rogue/gen: run `py tools/lift.py` first (README)")
endif()
file(GLOB LIFTED CONFIGURE_DEPENDS "${GEN}/*.c")
set(RUNTIME src/main.c src/machine.c src/dos.c src/video.c src/audio.c src/host.c)

if(NINTENDO_3DS)
    add_executable(rogue ${RUNTIME} src/port3ds.c ${LIFTED})
    target_include_directories(rogue PRIVATE src "${GEN}" "${PCRECOMP_HOME}/runtime")
    target_compile_options(rogue PRIVATE -O2 -w -fwrapv -fno-strict-aliasing)
    target_link_libraries(rogue PRIVATE ctru m)
    ctr_generate_smdh(rogue.smdh NAME "Rogue" DESCRIPTION "The Epyx DOS game, recompiled (pcrecomp)" AUTHOR "rogue-recomp")
    ctr_create_3dsx(rogue SMDH rogue.smdh)
    return()
endif()

if(MSVC)
    add_compile_options(/W1 /wd4996 /wd4244 /wd4146 /wd4102 /wd4101 /wd4267 /wd4018 /wd4305)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    add_link_options(/STACK:16777216)   # lifted call chains are deep
    set(HOST_LIBS user32 gdi32 winmm)
else()
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
    add_compile_options(-w -fwrapv -fno-strict-aliasing)   # 16-bit arithmetic wraps; the lifted C aliases freely
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    set(HOST_LIBS PkgConfig::SDL2 m)
endif()

add_executable(rogue ${RUNTIME} ${LIFTED})
target_include_directories(rogue PRIVATE src "${GEN}" "${PCRECOMP_HOME}/runtime")
target_link_libraries(rogue PRIVATE ${HOST_LIBS})
