# Spark Desktop - third-party dependency resolution.
# Included by Telegram/CMakeLists.txt. Safe to include exactly once.
include_guard(GLOBAL)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
# Module D.2: linking llama.cpp and whisper.cpp statically with two divergent
# internal ggml trees produces duplicate ggml_* symbols (LNK2005 / ld errors).
# Choose exactly one of the two sanctioned strategies.
option(SPARK_GGML_UNIFIED "Build one shared ggml target for llama + whisper" ON)
option(SPARK_HIDDEN_MODULES "Build llama/whisper as hidden-visibility shared libs" OFF)
option(SPARK_HAS_SQLITE_VEC "Compile sqlite-vec vec0 into the SQLite driver" ON)
option(SPARK_ENABLE_ONNX "Enable ONNX Runtime INT8 embeddings" ON)
option(SPARK_ENABLE_LLAMA "Enable llama.cpp GGUF inference" ON)
option(SPARK_ENABLE_WHISPER "Enable whisper.cpp voice transcription" ON)
option(SPARK_ENABLE_PLUGINS "Enable embedded CPython 3.11 / pybind11" ON)
option(SPARK_ENABLE_DIRECTML "Enable ONNX Runtime DirectML EP (Windows)" OFF)
option(SPARK_ENABLE_COREML "Enable ONNX Runtime CoreML EP (macOS)" OFF)
option(SPARK_ENABLE_VULKAN "Enable GGML Vulkan offload" OFF)

if(SPARK_GGML_UNIFIED AND SPARK_HIDDEN_MODULES)
  message(FATAL_ERROR
    "Spark: choose either SPARK_GGML_UNIFIED or SPARK_HIDDEN_MODULES, not both.")
endif()

set(SPARK_LLAMA_DIR "" CACHE PATH "Path to a llama.cpp checkout")
set(SPARK_WHISPER_DIR "" CACHE PATH "Path to a whisper.cpp checkout")
set(SPARK_GGML_DIR "" CACHE PATH "Path to a standalone ggml checkout")
set(SPARK_SQLITEVEC_C "" CACHE FILEPATH "Path to sqlite-vec.c")
set(SPARK_ONNXRUNTIME_ROOT "" CACHE PATH "ONNX Runtime install prefix")
set(SPARK_PYTHON_HOME "" CACHE PATH "Embedded CPython 3.11 prefix (python311.dll / libpython3.11.so)")
set(SPARK_RPL_INCLUDE_DIR "" CACHE PATH
  "Directory holding rpl/*.h; required by the hidden SHARED AI modules")

include(FetchContent)

# Resolve once, before spark_sources.cmake is included, so both module
# locations (Telegram/cmake and SourceFiles/spark/cmake) work.
if(NOT SPARK_SOURCE_ROOT)
  if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../spark_types.h")
    set(SPARK_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
  else()
    set(SPARK_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../SourceFiles")
  endif()
endif()

add_library(spark_deps INTERFACE)

# ---------------------------------------------------------------------------
# Qt 6.8+ (upstream tdesktop already finds Qt; only add what Spark needs)
# ---------------------------------------------------------------------------
if(NOT TARGET Qt6::Core)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Core Widgets)
endif()
target_link_libraries(spark_deps INTERFACE Qt6::Core Qt6::Widgets)
if(SPARK_RPL_INCLUDE_DIR)
  target_include_directories(spark_deps INTERFACE "${SPARK_RPL_INCLUDE_DIR}")
endif()

# ---------------------------------------------------------------------------
# SQLite 3.46+ and sqlite-vec (vec0 virtual tables)
# ---------------------------------------------------------------------------
find_package(SQLite3 REQUIRED)
option(SPARK_ENABLE_RUST_BACKEND "Build the composed Spark and Telegram Rust runtime" ON)
target_include_directories(spark_deps INTERFACE "${SQLite3_INCLUDE_DIRS}")
if(NOT SPARK_ENABLE_RUST_BACKEND)
  target_link_libraries(spark_deps INTERFACE SQLite::SQLite3)
endif()

if(SPARK_HAS_SQLITE_VEC)
  if(NOT SPARK_SQLITEVEC_C)
    FetchContent_Declare(
      sqlite_vec
      GIT_REPOSITORY https://github.com/asg017/sqlite-vec.git
      GIT_TAG v0.1.6
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(sqlite_vec)
    set(SPARK_SQLITEVEC_C "${sqlite_vec_SOURCE_DIR}/sqlite-vec.c")
  endif()
  if(NOT EXISTS "${SPARK_SQLITEVEC_C}")
    message(FATAL_ERROR "Spark: sqlite-vec.c not found at ${SPARK_SQLITEVEC_C}")
  endif()
  add_library(spark_sqlite_vec STATIC "${SPARK_SQLITEVEC_C}")
  target_include_directories(spark_sqlite_vec PUBLIC
    "${SQLite3_INCLUDE_DIRS}")
  set_target_properties(spark_sqlite_vec PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)
  target_compile_definitions(spark_sqlite_vec PRIVATE
    SQLITE_CORE
    SQLITE_THREADSAFE=1)
  target_link_libraries(spark_deps INTERFACE spark_sqlite_vec)
  target_compile_definitions(spark_deps INTERFACE SPARK_HAS_SQLITE_VEC=1)
endif()

# ---------------------------------------------------------------------------
# OpenSSL 3.2+ : Argon2id (EVP_KDF) + AES-256-GCM archive encryption
# ---------------------------------------------------------------------------
find_package(OpenSSL 3.0 REQUIRED)
target_link_libraries(spark_deps INTERFACE OpenSSL::Crypto)

# ---------------------------------------------------------------------------
# FFmpeg : .ogg/Opus and .mp4 -> 16 kHz mono float32 PCM for whisper.cpp
# ---------------------------------------------------------------------------
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(SPARK_FFMPEG IMPORTED_TARGET
    libavcodec libavformat libavutil libswresample)
endif()
if(SPARK_FFMPEG_FOUND)
  target_link_libraries(spark_deps INTERFACE PkgConfig::SPARK_FFMPEG)
else()
  find_path(SPARK_FFMPEG_INCLUDE_DIR libavcodec/avcodec.h REQUIRED)
  find_library(AVCODEC_LIBRARY avcodec REQUIRED)
  find_library(AVFORMAT_LIBRARY avformat REQUIRED)
  find_library(AVUTIL_LIBRARY avutil REQUIRED)
  find_library(SWRESAMPLE_LIBRARY swresample REQUIRED)
  target_include_directories(spark_deps INTERFACE "${SPARK_FFMPEG_INCLUDE_DIR}")
  target_link_libraries(spark_deps INTERFACE
    ${AVCODEC_LIBRARY} ${AVFORMAT_LIBRARY}
    ${AVUTIL_LIBRARY} ${SWRESAMPLE_LIBRARY})
endif()
target_compile_definitions(spark_deps INTERFACE SPARK_HAS_FFMPEG=1)

# ---------------------------------------------------------------------------
# Embedded CPython 3.11 + pybind11::embed (Module C)
# ---------------------------------------------------------------------------
if(SPARK_ENABLE_PLUGINS)
  find_package(Python3 3.11 REQUIRED
    COMPONENTS Interpreter Development.Embed Development.Module)
  find_package(pybind11 CONFIG QUIET)
  if(NOT pybind11_FOUND)
    FetchContent_Declare(
      pybind11
      GIT_REPOSITORY https://github.com/pybind/pybind11.git
      GIT_TAG v2.13.6
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(pybind11)
  endif()
  target_link_libraries(spark_deps INTERFACE
    pybind11::embed Python3::Python)
  target_compile_definitions(spark_deps INTERFACE SPARK_ENABLE_PLUGINS=1)
  set(SPARK_PYTHON_EXECUTABLE "${Python3_EXECUTABLE}")
  if(NOT SPARK_PYTHON_HOME)
    get_filename_component(SPARK_PYTHON_HOME
      "${Python3_EXECUTABLE}" DIRECTORY)
    get_filename_component(SPARK_PYTHON_HOME
      "${SPARK_PYTHON_HOME}" DIRECTORY)
  endif()
endif()

# ---------------------------------------------------------------------------
# ONNX Runtime C++ API (Module D.3)
# ---------------------------------------------------------------------------
if(SPARK_ENABLE_ONNX)
  if(SPARK_ONNXRUNTIME_ROOT)
    find_path(SPARK_ORT_INCLUDE_DIR onnxruntime_cxx_api.h
      PATHS "${SPARK_ONNXRUNTIME_ROOT}/include" REQUIRED)
    find_library(SPARK_ORT_LIBRARY onnxruntime
      PATHS "${SPARK_ONNXRUNTIME_ROOT}/lib" REQUIRED)
    target_include_directories(spark_deps INTERFACE "${SPARK_ORT_INCLUDE_DIR}")
    target_link_libraries(spark_deps INTERFACE "${SPARK_ORT_LIBRARY}")
  else()
    find_path(SPARK_ORT_INCLUDE_DIR onnxruntime_cxx_api.h REQUIRED)
    find_library(SPARK_ORT_LIBRARY onnxruntime REQUIRED)
    target_include_directories(spark_deps INTERFACE "${SPARK_ORT_INCLUDE_DIR}")
    target_link_libraries(spark_deps INTERFACE "${SPARK_ORT_LIBRARY}")
  endif()
  target_compile_definitions(spark_deps INTERFACE SPARK_ENABLE_ONNX=1)
  if(SPARK_ENABLE_DIRECTML AND WIN32)
    target_compile_definitions(spark_deps INTERFACE SPARK_ENABLE_DIRECTML=1)
  endif()
  if(SPARK_ENABLE_COREML AND APPLE)
    target_compile_definitions(spark_deps INTERFACE SPARK_ENABLE_COREML=1)
    target_link_libraries(spark_deps INTERFACE "-framework CoreML")
  endif()
endif()

# ---------------------------------------------------------------------------
# llama.cpp + whisper.cpp + ggml (Module D.2)
# ---------------------------------------------------------------------------
function(spark_fetch_ggml_family)
  if(NOT SPARK_GGML_DIR)
    FetchContent_Declare(spark_ggml
      GIT_REPOSITORY https://github.com/ggml-org/ggml.git
      GIT_TAG master GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(spark_ggml)
  else()
    add_subdirectory("${SPARK_GGML_DIR}" "${CMAKE_BINARY_DIR}/spark_ggml")
  endif()
  if(NOT SPARK_LLAMA_DIR)
    FetchContent_Declare(spark_llama
      GIT_REPOSITORY https://github.com/ggml-org/llama.cpp.git
      GIT_TAG b4600   GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(spark_llama)
  else()
    add_subdirectory("${SPARK_LLAMA_DIR}" "${CMAKE_BINARY_DIR}/spark_llama")
  endif()
  if(NOT SPARK_WHISPER_DIR)
    FetchContent_Declare(spark_whisper
      GIT_REPOSITORY https://github.com/ggerganov/whisper.cpp.git
      GIT_TAG v1.7.4  GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(spark_whisper)
  else()
    add_subdirectory("${SPARK_WHISPER_DIR}" "${CMAKE_BINARY_DIR}/spark_whisper")
  endif()
endfunction()

if(SPARK_ENABLE_LLAMA OR SPARK_ENABLE_WHISPER)
  if(SPARK_GGML_UNIFIED)
    # Preferred: a single shared libggml target that both engines link against.
    # llama.cpp / whisper.cpp must be built with LLAMA_BUILD_... options that
    # disable their vendored ggml copies (see the variables below).
    set(GGML_BUILD_SHARED ON CACHE BOOL "" FORCE)
    set(GGML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GGML_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    if(SPARK_ENABLE_VULKAN)
      set(GGML_VULKAN ON CACHE BOOL "" FORCE)
      target_compile_definitions(spark_deps INTERFACE SPARK_ENABLE_VULKAN=1)
    endif()
    spark_fetch_ggml_family()
    if(MSVC AND TARGET llama)
      # MSVC reports __cplusplus as 199711L unless /Zc:__cplusplus is given, so
      # llama.cpp b4600's `#if __cplusplus >= 202000L` branch in llama-chat.cpp
      # is not taken and its LU8() helper expands to a bare u8"" literal. With
      # /std:c++20 that literal is a char8_t array, which the library then
      # passes to const char* parameters and to std::stringstream. Those
      # revisions are written for the C++17 meaning of u8"", which this flag
      # restores. ggml and whisper.cpp contain no u8 literals at all.
      target_compile_options(llama PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:/Zc:char8_t->")
    endif()
    if(TARGET ggml)
      target_link_libraries(spark_deps INTERFACE ggml)
    endif()
    if(TARGET llama)
      target_link_libraries(spark_deps INTERFACE llama)
    endif()
    if(TARGET whisper)
      target_link_libraries(spark_deps INTERFACE whisper)
    endif()
    target_compile_definitions(spark_deps INTERFACE
      SPARK_ENABLE_LLAMA=$<BOOL:${SPARK_ENABLE_LLAMA}>
      SPARK_ENABLE_WHISPER=$<BOOL:${SPARK_ENABLE_WHISPER}>)
  else()
    # Alternative (Module D.2 strategy 2): two dynamic modules exporting only
    # the spark_ai_* C ABI. The application TU is a pure C-ABI client and never
    # links llama/whisper/ggml, so no duplicate ggml_* symbols can appear.
    spark_fetch_ggml_family()
    foreach(module llama whisper)
      string(TOUPPER "${module}" MODULE_UPPER)
      if(NOT SPARK_ENABLE_${MODULE_UPPER})
        continue()
      endif()
      add_library(spark_${module}_engine SHARED
        "${SPARK_SOURCE_ROOT}/spark/ai/spark_${module}_engine.cpp")
      set_target_properties(spark_${module}_engine PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
      # Only spark_ai_* C ABI functions are marked SPARK_AI_EXPORT; every
      # internal ggml_* symbol stays hidden so the two modules can coexist.
      # SPARK_AI_MODULE_TU is PRIVATE to the module: it selects dllexport and
      # compiles the real backend. The application only sees the INTERFACE
      # SPARK_HIDDEN_MODULE_* define and therefore compiles the client path.
      target_compile_definitions(spark_${module}_engine PRIVATE
        SPARK_AI_MODULE_TU=1
        SPARK_HIDDEN_MODULE_${MODULE_UPPER}=1)
      if(TARGET ${module})
        target_link_libraries(spark_${module}_engine PRIVATE ${module})
      endif()
      if(TARGET ggml)
        target_link_libraries(spark_${module}_engine PRIVATE ggml)
      endif()
      target_link_libraries(spark_${module}_engine PRIVATE Qt6::Core)
      set(_spark_module_includes
        "${SPARK_SOURCE_ROOT}")
      if(SPARK_RPL_INCLUDE_DIR)
        list(APPEND _spark_module_includes "${SPARK_RPL_INCLUDE_DIR}")
      endif()
      target_include_directories(spark_${module}_engine PRIVATE
        ${_spark_module_includes})
      if(module STREQUAL "whisper")
        # The module performs FFmpeg PCM decoding itself.
        if(TARGET PkgConfig::SPARK_FFMPEG)
          target_link_libraries(spark_${module}_engine PRIVATE
            PkgConfig::SPARK_FFMPEG)
        elseif(SPARK_FFMPEG_INCLUDE_DIR)
          target_include_directories(spark_${module}_engine PRIVATE
            "${SPARK_FFMPEG_INCLUDE_DIR}")
          target_link_libraries(spark_${module}_engine PRIVATE
            ${AVCODEC_LIBRARY} ${AVFORMAT_LIBRARY}
            ${AVUTIL_LIBRARY} ${SWRESAMPLE_LIBRARY})
        endif()
        target_compile_definitions(spark_${module}_engine PRIVATE
          SPARK_HAS_FFMPEG=1)
      endif()
      target_compile_definitions(spark_deps INTERFACE
        SPARK_HIDDEN_MODULE_${MODULE_UPPER}=1)
      target_link_libraries(spark_deps INTERFACE spark_${module}_engine)
    endforeach()
  endif()
endif()

# ---------------------------------------------------------------------------
# Win64: keep Spark's redistributable DLLs out of the loader's first pass
# ---------------------------------------------------------------------------
# cmake/options_win.cmake links with /DEPENDENTLOADFLAG:0x800
# (LOAD_LIBRARY_SEARCH_SYSTEM32), which is a deliberate DLL-hijacking hardening
# for the statically linked upstream binary: every statically imported DLL must
# live in System32. Spark adds genuinely redistributable dependencies
# (embedded CPython, ONNX Runtime, the MSVC OpenMP runtime) that must ship next
# to the executable, so a hard import of them makes the process die at load
# time with 0xC0000135 before main() runs.
#
# Delay-loading them keeps the hardening for the OS libraries and moves these
# three to first use, where the normal search order (the directory holding
# Spark.exe, then PATH) applies.
if(WIN32 AND MSVC AND TARGET Telegram)
  set(_spark_delay_load_dlls "")
  # python311.dll cannot be delay-loaded: pybind11 imports Python DATA symbols
  # (e.g. __imp_PyType_Type), which LNK1194 rejects. It stays a normal import
  # and is resolved from the application directory, which the integrator
  # enables by widening /DEPENDENTLOADFLAG from SYSTEM32-only to
  # SYSTEM32|APPLICATION_DIR in cmake/options_win.cmake.
  if(SPARK_ENABLE_ONNX)
    list(APPEND _spark_delay_load_dlls "onnxruntime.dll")
  endif()
  if(SPARK_ENABLE_LLAMA OR SPARK_ENABLE_WHISPER)
    list(APPEND _spark_delay_load_dlls "VCOMP140.DLL")
  endif()
  foreach(_spark_delay_dll IN LISTS _spark_delay_load_dlls)
    target_link_options(Telegram PRIVATE "/DELAYLOAD:${_spark_delay_dll}")
  endforeach()
  message(STATUS "Spark deps: delay-loading ${_spark_delay_load_dlls}")
endif()

message(STATUS "Spark deps: ggml unified=${SPARK_GGML_UNIFIED}, "
               "hidden modules=${SPARK_HIDDEN_MODULES}, "
               "sqlite-vec=${SPARK_HAS_SQLITE_VEC}, "
               "plugins=${SPARK_ENABLE_PLUGINS}, onnx=${SPARK_ENABLE_ONNX}")
