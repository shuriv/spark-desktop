# Spark and upstream Rust dependencies share one static archive and CRT.
include_guard(GLOBAL)

option(SPARK_ENABLE_RUST_BACKEND "Build the composed Spark and Telegram Rust runtime" ON)
add_library(spark_rs_deps INTERFACE)
if(NOT SPARK_ENABLE_RUST_BACKEND)
  target_compile_definitions(spark_rs_deps INTERFACE SPARK_HAS_SPARK_RS=0)
  return()
endif()

find_program(SPARK_RUSTC_EXECUTABLE NAMES rustc REQUIRED)
find_program(SPARK_CARGO_EXECUTABLE NAMES cargo REQUIRED)
set(RUSTC "${SPARK_RUSTC_EXECUTABLE}" CACHE FILEPATH "Rust compiler" FORCE)
set(CARGO "${SPARK_CARGO_EXECUTABLE}" CACHE FILEPATH "Cargo" FORCE)

set(SPARK_RS_MANIFEST "" CACHE FILEPATH "Spark Rust manifest")
if(NOT SPARK_RS_MANIFEST)
  get_filename_component(SPARK_RS_MANIFEST
    "${SPARK_SOURCE_ROOT}/spark/rs/Cargo.toml" ABSOLUTE)
endif()
set(SPARK_TDESKTOP_RUST_MANIFEST "${libs_loc}/tdesktop_rust/Cargo.toml"
  CACHE FILEPATH "Upstream Rust aggregate source manifest")
foreach(manifest IN ITEMS SPARK_RS_MANIFEST SPARK_TDESKTOP_RUST_MANIFEST)
  if(NOT EXISTS "${${manifest}}")
    message(FATAL_ERROR "Spark: missing ${manifest}; source composition is required")
  endif()
endforeach()
if(NOT TARGET external_tdesktop_rust_native)
  message(FATAL_ERROR "Spark: the upstream Rust target must exist before composition")
endif()

get_filename_component(SPARK_RS_DIR "${SPARK_RS_MANIFEST}" DIRECTORY)
get_filename_component(SPARK_COMPOSER
  "${SPARK_SOURCE_ROOT}/../../scripts/compose_native_runtime.py" ABSOLUTE)
if(NOT EXISTS "${SPARK_COMPOSER}")
  message(FATAL_ERROR "Spark: compose_native_runtime.py was not staged into the checkout")
endif()
set(SPARK_NATIVE_CRATE_DIR "${CMAKE_BINARY_DIR}/spark_native_runtime/crate")
execute_process(
  COMMAND "${SPARK_PYTHON_EXECUTABLE}" "${SPARK_COMPOSER}"
    --spark-manifest "${SPARK_RS_MANIFEST}"
    --upstream-manifest "${SPARK_TDESKTOP_RUST_MANIFEST}"
    --output "${SPARK_NATIVE_CRATE_DIR}"
    --sqlcipher
  RESULT_VARIABLE SPARK_COMPOSE_RESULT
  OUTPUT_VARIABLE SPARK_COMPOSE_OUTPUT
  ERROR_VARIABLE SPARK_COMPOSE_ERROR)
if(NOT SPARK_COMPOSE_RESULT EQUAL 0)
  message(FATAL_ERROR "Spark Rust composition failed: ${SPARK_COMPOSE_ERROR}${SPARK_COMPOSE_OUTPUT}")
endif()

include(FetchContent)
set(SPARK_CORROSION_TAG "v0.6.0" CACHE STRING "Corrosion release tag")
FetchContent_Declare(corrosion
  GIT_REPOSITORY https://github.com/corrosion-rs/corrosion.git
  GIT_TAG "${SPARK_CORROSION_TAG}"
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(corrosion)
if(NOT COMMAND corrosion_import_crate)
  include("${corrosion_SOURCE_DIR}/cmake/Corrosion.cmake")
endif()
corrosion_import_crate(MANIFEST_PATH "${SPARK_NATIVE_CRATE_DIR}/Cargo.toml")
if(NOT TARGET spark_native_runtime-static)
  message(FATAL_ERROR "Spark: Corrosion did not produce the composed static archive")
endif()
set(SPARK_RS_ARCHIVE_TARGET spark_native_runtime-static)
get_filename_component(SPARK_CRYPTO_LIB_DIR "${OPENSSL_CRYPTO_LIBRARY}" DIRECTORY)
corrosion_set_env_vars(spark_native_runtime
  "RUSTC=${SPARK_RUSTC_EXECUTABLE}"
  "CARGO=${SPARK_CARGO_EXECUTABLE}"
  "CARGO_BUILD_JOBS=1"
  "OPENSSL_LIB_DIR=$<TARGET_FILE_DIR:OpenSSL::Crypto>"
  "OPENSSL_INCLUDE_DIR=${OPENSSL_INCLUDE_DIR}")
if(MSVC)
  corrosion_set_env_vars(spark_native_runtime
    "RUSTFLAGS=-C target-feature=+crt-static"
    "CFLAGS=$<IF:$<CONFIG:Debug>,/MTd,/MT>"
    "CXXFLAGS=$<IF:$<CONFIG:Debug>,/MTd,/MT>")
endif()

function(spark_finalize_native_archive)
  get_target_property(default_location spark_native_runtime-static IMPORTED_LOCATION)
  foreach(config IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    get_target_property(location spark_native_runtime-static "IMPORTED_LOCATION_${config}")
    if(NOT location)
      set(location "${default_location}")
    endif()
    if(location)
      set_property(TARGET external_tdesktop_rust_native
        PROPERTY "IMPORTED_LOCATION_${config}" "${location}")
    endif()
  endforeach()
  if(NOT default_location)
    message(FATAL_ERROR "Spark: composed Rust archive location was not finalized")
  endif()
  set_property(TARGET external_tdesktop_rust_native
    PROPERTY IMPORTED_LOCATION "${default_location}")
endfunction()
cmake_language(DEFER CALL spark_finalize_native_archive)
add_dependencies(external_tdesktop_rust_native spark_native_runtime)
target_compile_definitions(spark_rs_deps INTERFACE SPARK_HAS_SPARK_RS=1 SPARK_HAS_SQLCIPHER=1)
target_include_directories(spark_rs_deps INTERFACE "${SPARK_RS_DIR}/include")
target_link_libraries(spark_rs_deps INTERFACE external_tdesktop_rust_native)

set(SPARK_RUNTIME_ROOTS
  spark_native_runtime_version spark_rs_init_runtime spark_rs_tokenize spark_rs_sanitize_url
  spark_rs_strip_watermarks spark_rs_scan_plugin spark_rs_embed_texts
  spark_rs_diff_revisions spark_rs_ring_put spark_rs_ring_take
  spark_rs_rrf_fuse spark_rs_free_string)
foreach(symbol IN LISTS SPARK_RUNTIME_ROOTS)
  if(MSVC)
    target_link_options(spark_rs_deps INTERFACE "/INCLUDE:${symbol}")
  elseif(APPLE)
    target_link_options(spark_rs_deps INTERFACE "LINKER:-u,_${symbol}")
  else()
    target_link_options(spark_rs_deps INTERFACE "LINKER:-u,${symbol}")
  endif()
endforeach()

add_custom_target(spark_rs_stage DEPENDS spark_native_runtime)
set(SPARK_RS_STAGED_ARCHIVE "$<TARGET_FILE:external_tdesktop_rust_native>")
message(STATUS "Spark: one composed Rust/SQLite static archive; no forced duplicate symbols")
