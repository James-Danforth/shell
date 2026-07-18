cmake_minimum_required(VERSION 3.15)
project(cshell C CXX)

# Set standard C compilation flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Source files
set(SOURCES
    src/main.c
    src/parser.c
    src/executor.c
    src/ai.c
)

# Header files
set(HEADERS
    src/parser.h
    src/executor.h
    src/ai.h
)

# Define executable
add_executable(cshell ${SOURCES} ${HEADERS})

# Include directory
target_include_directories(cshell PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Enable compiler optimizations for Release builds
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    message(STATUS "Configuring Release build optimizations...")
    
    # Interprocedural Optimization (LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT error)
    if(ipo_supported)
        set_target_properties(cshell PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
        message(STATUS "Link-Time Optimization (LTO) enabled.")
    else()
        message(STATUS "Link-Time Optimization (LTO) not supported: ${error}")
    endif()

    if(MSVC)
        # MSVC Speed and Size Optimizations
        # /O2: Maximize speed
        # /Gy: Enable function-level linking
        # /Gw: Optimize global data
        # /GL: Whole program optimization (LTO)
        target_compile_options(cshell PRIVATE /O2 /Gy /Gw /GL)
        target_link_options(cshell PRIVATE /OPT:REF /OPT:ICF /LTCG)
    else()
        # GCC/Clang Speed and Size Optimizations
        # -O3: Aggressive optimizations for speed
        # -fomit-frame-pointer: Free up a register for speed
        # -ffunction-sections -fdata-sections: Put functions/data in their own sections to allow stripping unused code
        # -flto: Link-time optimization
        target_compile_options(cshell PRIVATE -O3 -fomit-frame-pointer -ffunction-sections -fdata-sections)
        
        # Linker options
        if(APPLE)
            target_link_options(cshell PRIVATE -Wl,-dead_strip)
        else()
            target_link_options(cshell PRIVATE -Wl,--gc-sections)
        endif()
    endif()
endif()

# Future llama.cpp integration placeholders
# In a future phase, we will add llama.cpp as a subdirectory or find package:
#
# Disable building llama.cpp examples, tests, and server to speed up compile times significantly
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "Build llama.cpp examples" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "Build llama.cpp tests" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "Build llama.cpp server" FORCE)

# Force llama.cpp to build as a static library so cshell.exe is a single self-contained binary
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)

add_subdirectory(llama.cpp EXCLUDE_FROM_ALL)
target_link_libraries(cshell PRIVATE llama)
target_compile_definitions(cshell PRIVATE WITH_LLAMA)

