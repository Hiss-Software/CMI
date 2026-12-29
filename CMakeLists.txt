cmake_minimum_required(VERSION 3.24)
project(CPUMoreInfo LANGUAGES C CXX ASM RC)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cmi
    src/main.cpp
    src/sys/cpu_info.cpp
    src/sys/temp.cpp                # MSR temperature (Intel) + ACPI zones via WMI
    src/sys/spd.cpp                 # SPD read over SMBus
    src/sys/kernel/cmi_kernel.cpp   # WinRing0 wrapper (MSR + SMBus)
    src/asm/cpu_asm.S
    resources.rc                    # exe icon
)

# so windres can find cmi.ico in the project root
set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} -I ${CMAKE_SOURCE_DIR}")

# Allow includes like "sys/..." and "kernel/..." from any source file.
target_include_directories(cmi PRIVATE src)

# --- raylib: use a locally installed static build if present, otherwise
#     fall back to building it from sources via FetchContent ---
find_package(raylib QUIET)

if(raylib_FOUND)
    # Local package found. Note: the MSYS2 raylib package is built SHARED,
    # so this path links raylib.dll and the exe is NOT fully static.
    message(STATUS "raylib: using system package")
    target_link_libraries(cmi PRIVATE raylib)
else()
    message(STATUS "raylib: not found, fetching static build from sources")
    include(FetchContent)
    set(BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(raylib
        GIT_REPOSITORY https://github.com/raysan5/raylib.git
        GIT_TAG 5.5
    )
    FetchContent_MakeAvailable(raylib)
    target_link_libraries(cmi PRIVATE raylib)
endif()

target_link_libraries(cmi PRIVATE
    powrprof
    ole32 oleaut32 uuid wbemuuid
)

# Fully static exe: no libstdc++/libgcc/winpthread DLL dependency
target_link_options(cmi PRIVATE -static -static-libgcc -static-libstdc++)
