# CMake toolchain file for cross-compiling Windows x64 MSVC-ABI targets on Linux
# using clang-cl, lld-link, llvm-lib, llvm-mt, llvm-rc, and an xwin WinSDK/CRT sysroot.
#
# Expected environment:
#   XWIN_DIR  Path to an `xwin splat` output containing `crt/` and `sdk/`.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XWIN_DIR)

if(DEFINED ENV{XWIN_DIR} AND NOT "$ENV{XWIN_DIR}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{XWIN_DIR}" _XWIN_DIR)
elseif(NOT DEFINED XWIN_DIR)
    message(FATAL_ERROR "xwin-msvc.cmake requires XWIN_DIR env var or cache variable pointing to xwin splat directory")
else()
    file(TO_CMAKE_PATH "${XWIN_DIR}" _XWIN_DIR)
endif()

if(NOT EXISTS "${_XWIN_DIR}/crt/include" OR NOT EXISTS "${_XWIN_DIR}/sdk/include/um")
    message(FATAL_ERROR "Invalid XWIN_DIR '${_XWIN_DIR}': missing crt/include or sdk/include/um")
endif()

find_program(CMAKE_C_COMPILER NAMES clang-cl REQUIRED)
find_program(CMAKE_CXX_COMPILER NAMES clang-cl REQUIRED)
find_program(CMAKE_LINKER NAMES lld-link REQUIRED)
find_program(CMAKE_AR NAMES llvm-lib REQUIRED)
find_program(CMAKE_MT NAMES llvm-mt REQUIRED)
find_program(CMAKE_RC_COMPILER NAMES llvm-rc REQUIRED)

set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)

# On a cross host, skip try_compile linking checks that expect target execution or early lib resolution,
# or ensure linker flags point cleanly at xwin libs. Using /Brepro avoids nondeterministic timestamps.
set(_XWIN_INCLUDES
    "-imsvc\"${_XWIN_DIR}/crt/include\""
    "-imsvc\"${_XWIN_DIR}/sdk/include/ucrt\""
    "-imsvc\"${_XWIN_DIR}/sdk/include/um\""
    "-imsvc\"${_XWIN_DIR}/sdk/include/shared\""
    "-imsvc\"${_XWIN_DIR}/sdk/include/winrt\""
    "-imsvc\"${_XWIN_DIR}/sdk/include/cppwinrt\""
)
string(JOIN " " _XWIN_INC_STR ${_XWIN_INCLUDES})

get_filename_component(_XC2_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(_XWIN_COMMON_FLAGS "--target=x86_64-pc-windows-msvc -fms-compatibility-version=19.44 /Brepro \"-clang:-ffile-prefix-map=${_XC2_REPO_ROOT}=.\" \"-clang:-ffile-prefix-map=${_XWIN_DIR}=/xwin\" ${_XWIN_INC_STR}")
set(CMAKE_C_FLAGS_INIT "${_XWIN_COMMON_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_XWIN_COMMON_FLAGS}")

# llvm-rc expects -I (not /I) for include directories.
set(CMAKE_RC_FLAGS_INIT "-I\"${_XWIN_DIR}/crt/include\" -I\"${_XWIN_DIR}/sdk/include/ucrt\" -I\"${_XWIN_DIR}/sdk/include/um\" -I\"${_XWIN_DIR}/sdk/include/shared\"")

set(_XWIN_LIBDIRS
    "/LIBPATH:\"${_XWIN_DIR}/crt/lib/x86_64\""
    "/LIBPATH:\"${_XWIN_DIR}/sdk/lib/ucrt/x86_64\""
    "/LIBPATH:\"${_XWIN_DIR}/sdk/lib/um/x86_64\""
)
string(JOIN " " _XWIN_LIB_STR ${_XWIN_LIBDIRS})

set(_XWIN_LINK_COMMON "/MACHINE:X64 /Brepro /pdbaltpath:%_PDB% ${_XWIN_LIB_STR}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_XWIN_LINK_COMMON}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_XWIN_LINK_COMMON}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_XWIN_LINK_COMMON}")

# Allow explicit third-party paths outside XWIN_DIR (e.g. NXRT_VORBIS_ROOT, NXRT_LIBVPX_ROOT) while blocking Linux system dirs.
set(CMAKE_SYSTEM_IGNORE_PATH "/usr/include;/usr/local/include;/usr/lib;/usr/lib64;/lib;/lib64")
set(CMAKE_FIND_ROOT_PATH "${_XWIN_DIR}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
