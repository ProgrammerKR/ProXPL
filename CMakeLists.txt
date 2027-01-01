cmake_minimum_required(VERSION 3.15)

# --- Version Extraction ---
file(READ "include/prox/version.h" VER_HEADER)
string(REGEX MATCH "#define PROXPL_VERSION_MAJOR ([0-9]+)" _ ${VER_HEADER})
set(VER_MAJOR ${CMAKE_MATCH_1})
string(REGEX MATCH "#define PROXPL_VERSION_MINOR ([0-9]+)" _ ${VER_HEADER})
set(VER_MINOR ${CMAKE_MATCH_1})
string(REGEX MATCH "#define PROXPL_VERSION_PATCH ([0-9]+)" _ ${VER_HEADER})
set(VER_PATCH ${CMAKE_MATCH_1})

project(ProXPL VERSION ${VER_MAJOR}.${VER_MINOR}.${VER_PATCH} LANGUAGES C CXX)

# Enable C and C++
enable_language(C CXX)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (WIN32)
  add_definitions(-D_CRT_SECURE_NO_WARNINGS -D_CRT_NONSTDC_NO_DEPRECATE)
endif()

if (MSVC)
  add_compile_options(/W4 /wd4244 /wd4245 /wd4267 /wd4100 /wd4200)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()


# --- Build Configuration ---
option(PROX_STATIC_BUILD "Build as a single static executable" ON)

if(PROX_STATIC_BUILD)
    add_definitions(-DPROX_STATIC)
    if(MSVC)
        # Set dynamic/static CRT for the whole project before targets are added
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        # Also add flags for older CMake versions or explicit control
        add_compile_options($<$<CONFIG:Release>:/MT> $<$<CONFIG:Debug>:/MTd>)
    endif()
endif()

# --- LLVM Configuration ---
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/modules")

# Add explicit hints for LLVM on Windows
if(WIN32)
    # First, verify if LLVM_DIR is set and valid
    if(LLVM_DIR AND NOT EXISTS "${LLVM_DIR}/LLVMConfig.cmake")
        message(WARNING "LLVM_DIR is set to '${LLVM_DIR}' but LLVMConfig.cmake not found there. Searching for LLVM...")
        unset(LLVM_DIR CACHE)
    endif()
    
    # If LLVM_DIR is not set or invalid, search common paths
    if(NOT LLVM_DIR)
        message(STATUS "Searching for LLVM on Windows...")
        set(LLVM_ROOT_HINTS
            "$ENV{LLVM_ROOT}"
            "$ENV{ProgramFiles}/LLVM"
            "$ENV{ProgramFiles\(x86\)}/LLVM"
            "C:/Program Files/LLVM"
            "C:/Program Files (x86)/LLVM"
            "C:/ProgramData/chocolatey/lib/llvm/tools/llvm"
        )

        set(LLVM_SEARCH_PATHS
            "$ENV{LLVM_DIR}"
        )

        foreach(llvm_root ${LLVM_ROOT_HINTS})
            if(llvm_root)
                list(APPEND CMAKE_PREFIX_PATH "${llvm_root}")
                list(APPEND LLVM_SEARCH_PATHS
                    "${llvm_root}/lib/cmake/llvm"
                    "${llvm_root}/lib/llvm/cmake"
                    "${llvm_root}/share/llvm/cmake"
                    "${llvm_root}/cmake"
                )
            endif()
        endforeach()

        list(REMOVE_DUPLICATES LLVM_SEARCH_PATHS)
        
        foreach(search_path ${LLVM_SEARCH_PATHS})
            if(search_path AND EXISTS "${search_path}/LLVMConfig.cmake")
                set(LLVM_DIR "${search_path}" CACHE PATH "LLVM CMake directory")
                message(STATUS "Found LLVM CMake files at: ${search_path}")
                break()
            endif()
        endforeach()
    endif()
endif()

# --- LLVM Configuration ---
if(WIN32)
    # Try to find LLVM, but don't require it on Windows
    find_package(LLVM CONFIG QUIET)
    
    # Fallback for Windows if config not found (common with official installers)
    if(NOT LLVM_FOUND)
        message(STATUS "LLVM Config not found. Attempting manual detection via llvm-config...")
        find_program(LLVM_CONFIG_EXE NAMES llvm-config llvm-config.exe
            HINTS 
                "${LLVM_ROOT}/bin" 
                "$ENV{LLVM_ROOT}/bin"
                "C:/LLVM/bin"
                "C:/Program Files/LLVM/bin"
        )
        
        if(LLVM_CONFIG_EXE)
            message(STATUS "Found llvm-config at: ${LLVM_CONFIG_EXE}")
            execute_process(COMMAND ${LLVM_CONFIG_EXE} --includedir OUTPUT_VARIABLE LLVM_INCLUDE_DIRS OUTPUT_STRIP_TRAILING_WHITESPACE)
            execute_process(COMMAND ${LLVM_CONFIG_EXE} --libdir OUTPUT_VARIABLE LLVM_LIBRARY_DIRS OUTPUT_STRIP_TRAILING_WHITESPACE)
            execute_process(COMMAND ${LLVM_CONFIG_EXE} --version OUTPUT_VARIABLE LLVM_PACKAGE_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE)
            
            # Convert to CMake paths
            file(TO_CMAKE_PATH "${LLVM_INCLUDE_DIRS}" LLVM_INCLUDE_DIRS)
            file(TO_CMAKE_PATH "${LLVM_LIBRARY_DIRS}" LLVM_LIBRARY_DIRS)
            
            set(LLVM_FOUND TRUE)
            set(LLVM_VERSION ${LLVM_PACKAGE_VERSION})
        endif()
    endif()
else()
    # LLVM was previously REQUIRED on Unix, which made no-LLVM builds
    # impossible even though backend_llvm.cpp is compiled only when
    # LLVM is found. Auto-detect instead; pass -DPROX_REQUIRE_LLVM=ON
    # to restore hard failure when LLVM is absent.
    option(PROX_REQUIRE_LLVM "Fail configuration if LLVM is not found" OFF)
    find_package(LLVM CONFIG QUIET)
    if(NOT LLVM_FOUND AND PROX_REQUIRE_LLVM)
        message(FATAL_ERROR "LLVM not found! Please install LLVM and set LLVM_DIR (or configure with PROX_REQUIRE_LLVM=OFF).")
    endif()
endif()

if(NOT LLVM_FOUND)
    message(WARNING "LLVM not found. Building without LLVM backend support (the interpreter/VM do not require it).")
else()
    # Ensure LLVM_INCLUDE_DIRS is set (sometimes it's LLVM_INCLUDE_DIR)
    if(NOT LLVM_INCLUDE_DIRS AND LLVM_INCLUDE_DIR)
        set(LLVM_INCLUDE_DIRS ${LLVM_INCLUDE_DIR})
    endif()

    message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
    message(STATUS "LLVM Include Dirs: ${LLVM_INCLUDE_DIRS}")
    message(STATUS "LLVM Library Dirs: ${LLVM_LIBRARY_DIRS}")
    message(STATUS "LLVM Definitions: ${LLVM_DEFINITIONS}")
endif()

# --- LibFFI Configuration ---
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
    pkg_check_modules(LIBFFI libffi)
endif()

if(NOT LIBFFI_FOUND)
    find_path(LIBFFI_INCLUDE_DIRS ffi.h)
    find_library(LIBFFI_LIBRARIES NAMES ffi libffi)
    if(LIBFFI_INCLUDE_DIRS AND LIBFFI_LIBRARIES)
        set(LIBFFI_FOUND TRUE)
    endif()
endif()

if(LIBFFI_FOUND)
    message(STATUS "Found LibFFI: ${LIBFFI_LIBRARIES}")
    include_directories(${LIBFFI_INCLUDE_DIRS})
    add_definitions(-DUSE_LIBFFI)
else()
    message(WARNING "LibFFI not found. FFI features will be disabled.")
endif()

if(LLVM_FOUND)
    if(COMMAND llvm_map_components_to_libnames)
        llvm_map_components_to_libnames(llvm_libs core support executionengine native ipo analysis transformutils bitwriter)
    elseif(LLVM_CONFIG_EXE)
        # Fallback for when LLVMConfig.cmake is missing but llvm-config works
        execute_process(COMMAND ${LLVM_CONFIG_EXE} --libnames core support executionengine native ipo analysis transformutils bitwriter 
            OUTPUT_VARIABLE llvm_libs OUTPUT_STRIP_TRAILING_WHITESPACE)
        string(REPLACE " " ";" llvm_libs "${llvm_libs}")
    else()
        # Final fallback: just try common library names
        set(llvm_libs LLVMCore LLVMSupport LLVMExecutionEngine LLVMAnalysis LLVMTarget)
    endif()
endif()

# Export symbols for Windows DLL
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

# --- Mimalloc Configuration ---
include(FetchContent)
FetchContent_Declare(
  mimalloc
  GIT_REPOSITORY https://github.com/microsoft/mimalloc.git
  GIT_TAG        v2.1.2
)
set(MI_BUILD_TESTS OFF CACHE INTERNAL "")
set(MI_BUILD_SHARED OFF CACHE INTERNAL "")
set(MI_BUILD_STATIC ON CACHE INTERNAL "")
set(MI_BUILD_OBJECT OFF CACHE INTERNAL "")
set(MI_OVERRIDE OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(mimalloc)

# --- Include Directories ---
include_directories(include)
include_directories(src)
include_directories(src/pxcf/include)
include_directories(src/pxcf/src)

# List of all C/C++ source files for the library, excluding those with a 'main' function
file(GLOB_RECURSE LIB_SOURCES "src/*.c")
file(GLOB_RECURSE LIB_SOURCES_CPP "src/*.cpp")

# If pxcf is cloned as a full repository, exclude its tests, cli, and examples from prox_core
file(GLOB_RECURSE PXCF_UNWANTED_SOURCES 
    "src/pxcf/tests/*.c" 
    "src/pxcf/tests/*.cpp" 
    "src/pxcf/cli/*.c" 
    "src/pxcf/cli/*.cpp" 
    "src/pxcf/examples/*.c"
    "src/pxcf/examples/*.cpp"
    "src/pxcf/bindings/*.c"
    "src/pxcf/bindings/*.cpp"
    "src/pxcf/integrations/*.c"
    "src/pxcf/integrations/*.cpp"
)
if(PXCF_UNWANTED_SOURCES)
    list(REMOVE_ITEM LIB_SOURCES ${PXCF_UNWANTED_SOURCES})
    list(REMOVE_ITEM LIB_SOURCES_CPP ${PXCF_UNWANTED_SOURCES})
endif()

# Handle LLVM Backend Source: Only include if LLVM was found
if(LLVM_FOUND)
    message(STATUS "LLVM backend enabled - including backend_llvm.cpp")
else()
    message(STATUS "LLVM backend disabled - excluding backend_llvm.cpp")
    list(REMOVE_ITEM LIB_SOURCES_CPP "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler/backend_llvm.cpp")
endif()

list(APPEND LIB_SOURCES ${LIB_SOURCES_CPP})

# Explicitly exclude files that contain a 'main()' function or are specific VM implementations
list(REMOVE_ITEM LIB_SOURCES 
    "${CMAKE_CURRENT_SOURCE_DIR}/src/main.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vm/vm_v2.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/protos/vm_register.c"
)

# Define the core library that all tools link against
add_library(prox_core STATIC ${LIB_SOURCES})
target_include_directories(prox_core PUBLIC include src)

if (LLVM_FOUND)
    target_include_directories(prox_core PRIVATE ${LLVM_INCLUDE_DIRS})
    target_compile_definitions(prox_core PRIVATE USE_LLVM_BACKEND)
    # Apply LLVM compile definitions globally as some headers might need them
    add_definitions(${LLVM_DEFINITIONS})
    target_link_libraries(prox_core PUBLIC ${llvm_libs})
endif()
if (LIBFFI_FOUND)
    target_link_libraries(prox_core PUBLIC ${LIBFFI_LIBRARIES})
endif()

# Link mimalloc
target_link_libraries(prox_core PUBLIC mimalloc-static)

if(UNIX)
    # System libraries prox_core itself depends on (threads in the
    # scheduler, dlopen in importer/FFI, libm throughout the VM).
    # These must be PUBLIC here so every consumer of prox_core
    # (proxpl, prm, and the C test executables) inherits them. They
    # were previously PRIVATE on the executables only, so test
    # executables failed to link (undefined fmod/pow/...) whenever
    # they happened to relink.
    target_link_libraries(prox_core PUBLIC pthread dl m)
endif()

if(WIN32)
    # Winsock for the real networking natives (src/stdlib/net_native.c).
    target_link_libraries(prox_core PUBLIC ws2_32)
endif()

# Aggressive optimizations for GCC/Clang in Release mode
if(NOT MSVC)
    target_compile_options(prox_core PRIVATE $<$<CONFIG:Release>:-O3 -flto>)
    if(NOT APPLE)
        target_link_options(prox_core PUBLIC $<$<CONFIG:Release>:-flto>)
    endif()
else()
    # Aggressive optimizations for MSVC in Release mode
    target_compile_options(prox_core PRIVATE $<$<CONFIG:Release>:/O2 /Ot /GL>)
    target_link_options(prox_core PUBLIC $<$<CONFIG:Release>:/LTCG>)
endif()

# Main executable
add_executable(proxpl src/main.c)
target_link_libraries(proxpl PRIVATE prox_core)

if(UNIX)
    # pthread/dl/m come PUBLIC via prox_core (see above). z/tinfo are
    # LLVM backend dependencies only: linking them unconditionally
    # broke no-LLVM builds on minimal systems without zlib/ncurses dev
    # packages.
    if(LLVM_FOUND)
        if(APPLE)
            target_link_libraries(proxpl PRIVATE z)
        else()
            target_link_libraries(proxpl PRIVATE z tinfo)
        endif()
    endif()
endif()

# --- IR Test Executable ---
add_executable(ir_gen_test tools/ir_gen_test.c)
target_link_libraries(ir_gen_test PRIVATE prox_core)

# --- LLVM Gen Test Executable ---
add_executable(llvm_gen_test tools/llvm_gen_test.c)
target_link_libraries(llvm_gen_test PRIVATE prox_core)

# --- PRM Executable ---
add_executable(prm tools/prm_main.c)
target_link_libraries(prm PRIVATE prox_core)
if(UNIX)
    # pthread/dl/m via prox_core PUBLIC (see above).
    if(LLVM_FOUND)
        if(APPLE)
            target_link_libraries(prm PRIVATE z)
        else()
            target_link_libraries(prm PRIVATE z tinfo)
        endif()
    endif()
endif()

# --- Optional components ---
option(BUILD_TESTS "Build tests" OFF)
option(BUILD_BENCH "Build benchmarks" OFF)
option(PROXPL_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(PROXPL_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(PROXPL_ENABLE_LSAN "Enable LeakSanitizer" OFF)

if(PROXPL_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()

if(PROXPL_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=undefined)
endif()

if(PROXPL_ENABLE_LSAN)
    add_compile_options(-fsanitize=leak -fno-omit-frame-pointer)
    add_link_options(-fsanitize=leak)
endif()

if (BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if (BUILD_BENCH)
  add_subdirectory(tools/bench)
endif()
