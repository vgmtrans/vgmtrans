# VGMTrans (c) 2002-2026
# Licensed under the zlib license
# Check the included LICENSE.txt for details

# Linux x64 toolchain file for GCC and Clang
# This defines the base flags for building on Linux x64

# Set these only when actually cross-compiling or
# CMake will think you are cross-compiling. 
if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(CMAKE_SYSTEM_NAME Linux)
endif()
if(NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
endif()

# Base flags shared by both C and C++ compilers
set(BASE_C_FLAGS
    -fvisibility=hidden     # Hide internal symbols by default (matches Windows behavior)
    -fno-omit-frame-pointer # Disable frame pointer omission for better debugging
)

# C++ specific flags
set(BASE_CXX_FLAGS
    ${BASE_C_FLAGS}
)

string(JOIN " " BASE_C_FLAGS_STR ${BASE_C_FLAGS})
string(JOIN " " BASE_CXX_FLAGS_STR ${BASE_CXX_FLAGS})

set(CMAKE_C_FLAGS_INIT "${CMAKE_C_FLAGS_INIT} ${BASE_C_FLAGS_STR}")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT} ${BASE_CXX_FLAGS_STR}")

set(CMAKE_C_FLAGS_DEBUG_INIT "${CMAKE_C_FLAGS_INIT} -O0 -g")
set(CMAKE_C_FLAGS_RELEASE_INIT "${CMAKE_C_FLAGS_INIT} -O3 -DNDEBUG")
set(CMAKE_CXX_FLAGS_DEBUG_INIT "${CMAKE_CXX_FLAGS_INIT} -O0 -g")
set(CMAKE_CXX_FLAGS_RELEASE_INIT "${CMAKE_CXX_FLAGS_INIT} -O3 -DNDEBUG")

# ~~~
# Reproducible builds
# ~~~

# Keep the checkout path out of __FILE__. Debug info is left alone, debuggers need the real paths
get_filename_component(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
string(APPEND CMAKE_C_FLAGS_INIT " -fmacro-prefix-map=\"${REPO_ROOT}/=\"")
string(APPEND CMAKE_CXX_FLAGS_INIT " -fmacro-prefix-map=\"${REPO_ROOT}/=\"")

# Make build rpaths into the build tree relative to the binary. Installing edits the
# build rpath out of the binary, but its length still affects the binary's layout
set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
