# MinGW-w64 x86_64 Windows cross-compilation toolchain for DevilutionX: Eternity
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(SYSTEM_BITS x64)

get_filename_component(_ETERNITY_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(ETERNITY_SYSROOT "${_ETERNITY_ROOT}/.deps/mingw-sysroot" CACHE PATH "Local MinGW-w64 sysroot")

set(CMAKE_C_COMPILER   "x86_64-w64-mingw32-gcc")
set(CMAKE_CXX_COMPILER "x86_64-w64-mingw32-g++")
set(CMAKE_RC_COMPILER  "x86_64-w64-mingw32-windres")
set(CMAKE_STRIP        "x86_64-w64-mingw32-strip")

set(CMAKE_FIND_ROOT_PATH
  "${ETERNITY_SYSROOT}"
  "/usr/x86_64-w64-mingw32"
)
list(PREPEND CMAKE_PREFIX_PATH "${ETERNITY_SYSROOT}")
list(APPEND CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES "/usr/x86_64-w64-mingw32/include")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)

# Target Windows 7+ APIs (required by libzt / Winsock2 / modern WASAPI)
# Use MinGW's canonical _timeval.h so lwip/sockets.h never redefines struct timeval under GCC -posix
set(CMAKE_C_FLAGS_INIT   "-D_WIN32_WINNT=0x0601 -DLWIP_TIMEVAL_PRIVATE=0 -include _timeval.h -isystem \"${ETERNITY_SYSROOT}/include\"")
set(CMAKE_CXX_FLAGS_INIT "-D_WIN32_WINNT=0x0601 -DLWIP_TIMEVAL_PRIVATE=0 -include _timeval.h -isystem \"${ETERNITY_SYSROOT}/include\"")

# Static GCC / C++ runtime linking (never leak libgcc_s_seh-1.dll or libstdc++-6.dll)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++ -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic")
