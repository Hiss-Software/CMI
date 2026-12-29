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

# --- raylib: system package only (no fetching, no vendored sources) ---
find_package(raylib REQUIRED)

target_link_libraries(cmi PRIVATE
    raylib
    powrprof
    ole32 oleaut32 uuid wbemuuid
    # libstdc++ and winpthread must be linked as ONE static group, after
    # the normal libraries: plain -static-libstdc++ leaves winpthread
    # dynamic because the gcc driver appends -lwinpthread last, after
    # libstdc++.a has already produced unresolved pthread references.
    "-Wl,-Bstatic,-lstdc++,-lwinpthread,-Bdynamic")

# libgcc statically; libstdc++/winpthread are handled by the group above.
target_link_options(cmi PRIVATE -static-libgcc)

# --- Copy runtime DLLs (raylib, glfw) next to the exe so it runs
#     directly from the build directory ---
find_file(RAYLIB_DLL NAMES libraylib.dll raylib.dll
    HINTS "$ENV{MINGW_PREFIX}/bin" /mingw64/bin /usr/bin)
find_file(GLFW_DLL NAMES glfw3.dll libglfw3.dll
    HINTS "$ENV{MINGW_PREFIX}/bin" /mingw64/bin /usr/bin)

set(RUNTIME_DLLS "")
if(RAYLIB_DLL)
    list(APPEND RUNTIME_DLLS "${RAYLIB_DLL}")
endif()
if(GLFW_DLL)
    list(APPEND RUNTIME_DLLS "${GLFW_DLL}")
endif()

if(RUNTIME_DLLS)
    add_custom_command(TARGET cmi POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${RUNTIME_DLLS} $<TARGET_FILE_DIR:cmi>
        COMMENT "Copying raylib/glfw runtime DLLs next to cmi.exe")
    message(STATUS "Runtime DLLs to copy: ${RUNTIME_DLLS}")
else()
    message(WARNING "raylib/glfw DLLs not found in PATH; the exe will rely on PATH at runtime")
endif()
