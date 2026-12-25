# VGMTrans (c) 2002-2026
# Licensed under the zlib license
# Check the included LICENSE.txt for details

# macOS Intel (x86_64h) toolchain file
# This defines the base flags for building on Intel Macs

# Set these only when actually cross-compiling or
# CMake will think you are cross-compiling. 
if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(CMAKE_SYSTEM_NAME Darwin)
endif()
if(NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
endif()

# Force the architecture and deployment target.
set(CMAKE_OSX_ARCHITECTURES "x86_64h" CACHE STRING "macOS Intel Architecture")
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "macOS Minimum OS Version")

# Base flags shared by both C and C++ compilers
set(BASE_C_FLAGS
    -fvisibility=hidden     # Hide internal symbols by default (reduces binary size/link time)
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
