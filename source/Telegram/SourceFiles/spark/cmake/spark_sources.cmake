# Spark Desktop - complete source manifest.
# Every path is relative to Telegram/SourceFiles (or Telegram/tools).
# Included by Telegram/CMakeLists.txt; keep this list in sync with new modules.
include_guard(GLOBAL)

# Resolve the include root for both supported module locations:
#   Telegram/cmake/                    -> Telegram/SourceFiles
#   Telegram/SourceFiles/spark/cmake/  -> Telegram/SourceFiles
if(NOT SPARK_SOURCE_ROOT)
  if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../spark_types.h")
    set(SPARK_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
  else()
    set(SPARK_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../SourceFiles")
  endif()
endif()

set(SPARK_CORE_HEADERS
  ${SPARK_SOURCE_ROOT}/spark/spark_types.h
  ${SPARK_SOURCE_ROOT}/spark/spark_i18n.h
  ${SPARK_SOURCE_ROOT}/spark/spark_settings.h
  ${SPARK_SOURCE_ROOT}/spark/spark_host.h
  ${SPARK_SOURCE_ROOT}/spark/spark_host_adapter.h
  ${SPARK_SOURCE_ROOT}/spark/spark_runtime.h
  ${SPARK_SOURCE_ROOT}/spark/spark_async.h
  ${SPARK_SOURCE_ROOT}/spark/core/spark_asset_installer.h
  ${SPARK_SOURCE_ROOT}/spark/fonts/spark_font_manager.h
  ${SPARK_SOURCE_ROOT}/spark/fonts/spark_font_catalog.h
  ${SPARK_SOURCE_ROOT}/spark/theme/spark_wallpaper_engine.h
  ${SPARK_SOURCE_ROOT}/spark/theme/spark_surface_theme.h
  ${SPARK_SOURCE_ROOT}/spark/storage/spark_schema.h
  ${SPARK_SOURCE_ROOT}/spark/storage/spark_database.h
  ${SPARK_SOURCE_ROOT}/spark/storage/spark_archive_crypto.h
  ${SPARK_SOURCE_ROOT}/spark/features/anti_delete_controller.h
  ${SPARK_SOURCE_ROOT}/spark/features/ghost_mode_controller.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_local_premium.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_media_radar.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_nextgen.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_power_tools.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_unified_inbox.h
  ${SPARK_SOURCE_ROOT}/spark/features/spark_url_sanitizer.h
  ${SPARK_SOURCE_ROOT}/spark/media/spark_media_studio.h
  ${SPARK_SOURCE_ROOT}/spark/plugins/spark_plugin_engine.h
  ${SPARK_SOURCE_ROOT}/spark/plugins/schema_bridge.h
  ${SPARK_SOURCE_ROOT}/spark/plugins/spark_python_modules.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_ai_engine.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_llama_engine.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_model_catalog.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_whisper_engine.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_embedding_engine.h
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_hybrid_search.h
  ${SPARK_SOURCE_ROOT}/spark/ui/command_palette_box.h
  ${SPARK_SOURCE_ROOT}/spark/ui/revisions_box.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_batch3_ui.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_font_manager_box.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_nextgen_ui.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_power_boxes.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_quick_hud_bar.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_settings_box.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_theme_studio.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_theme_studio_ui.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_storage_insights.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_vault_cart.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_workspaces_dev.h
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_visual_gallery.h
  ${SPARK_SOURCE_ROOT}/spark/ui/plugin_settings_box.h
)

set(SPARK_CORE_SOURCES
  ${SPARK_SOURCE_ROOT}/spark/spark_i18n.cpp
  ${SPARK_SOURCE_ROOT}/spark/spark_settings.cpp
  ${SPARK_SOURCE_ROOT}/spark/spark_host.cpp
  ${SPARK_SOURCE_ROOT}/spark/spark_host_adapter.cpp
  ${SPARK_SOURCE_ROOT}/spark/spark_runtime.cpp
  ${SPARK_SOURCE_ROOT}/spark/core/spark_asset_installer.cpp
  ${SPARK_SOURCE_ROOT}/spark/fonts/spark_font_manager.cpp
  ${SPARK_SOURCE_ROOT}/spark/fonts/spark_font_catalog.cpp
  ${SPARK_SOURCE_ROOT}/spark/theme/spark_wallpaper_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/theme/spark_surface_theme.cpp
  ${SPARK_SOURCE_ROOT}/spark/storage/spark_database.cpp
  ${SPARK_SOURCE_ROOT}/spark/storage/spark_archive_crypto.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/anti_delete_controller.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/ghost_mode_controller.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_local_premium.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_media_radar.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_nextgen.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_power_tools.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_unified_inbox.cpp
  ${SPARK_SOURCE_ROOT}/spark/features/spark_url_sanitizer.cpp
  ${SPARK_SOURCE_ROOT}/spark/media/spark_media_studio.cpp
  ${SPARK_SOURCE_ROOT}/spark/plugins/spark_plugin_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/plugins/schema_bridge.cpp
  ${SPARK_SOURCE_ROOT}/spark/plugins/spark_python_modules.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_ai_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_llama_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_model_catalog.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_whisper_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_embedding_engine.cpp
  ${SPARK_SOURCE_ROOT}/spark/ai/spark_hybrid_search.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/command_palette_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/revisions_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_ai_hub_ocr.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_batch3_ui.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_crm_threads_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_font_manager_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_multiaccount_dev_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_power_boxes.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_quick_hud_bar.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_settings_box.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_theme_studio.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_theme_studio_ui.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_storage_insights.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_vault_cart.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_v3_workspaces_dev.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/spark_visual_gallery.cpp
  ${SPARK_SOURCE_ROOT}/spark/ui/plugin_settings_box.cpp
)

# The TL name lookup table (C.3) is generated at configure/build time from
# Telegram/SourceFiles/mtproto/scheme/api.tl. It is deterministic for a given
# upstream revision and is regenerated whenever api.tl changes.
set(SPARK_TL_API "${SPARK_SOURCE_ROOT}/mtproto/scheme/api.tl")
set(SPARK_TL_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/spark_generated")
set(SPARK_TL_GENERATED_HEADER
  "${SPARK_TL_GENERATED_DIR}/spark_tl_names_generated.h")
file(MAKE_DIRECTORY "${SPARK_TL_GENERATED_DIR}")

if(SPARK_ENABLE_PLUGINS AND EXISTS "${SPARK_TL_API}")
  add_custom_command(
    OUTPUT "${SPARK_TL_GENERATED_HEADER}"
    COMMAND "${SPARK_PYTHON_EXECUTABLE}"
            "${SPARK_SOURCE_ROOT}/../tools/generate_tl_names.py"
            --api-tl "${SPARK_TL_API}"
            --output "${SPARK_TL_GENERATED_HEADER}"
    DEPENDS "${SPARK_TL_API}"
            "${SPARK_SOURCE_ROOT}/../tools/generate_tl_names.py"
    COMMENT "Spark: generating MTP typeId -> TL_* Python name table"
    VERBATIM)
  list(APPEND SPARK_CORE_SOURCES "${SPARK_TL_GENERATED_HEADER}")
  set_source_files_properties("${SPARK_TL_GENERATED_HEADER}"
    PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)
  add_custom_target(spark_tl_names
    DEPENDS "${SPARK_TL_GENERATED_HEADER}")
endif()

# Embedded Python SDK files are shipped next to the executable and added to
# sys.path by Spark::Plugins::PythonEngine before any plugin is imported.
set(SPARK_PYTHON_SDK_ROOT
  "${SPARK_SOURCE_ROOT}/spark/plugins/python_sdk")
set(SPARK_PYTHON_SDK_FILES
  ${SPARK_PYTHON_SDK_ROOT}/base_plugin.py
  ${SPARK_PYTHON_SDK_ROOT}/client_utils.py
  ${SPARK_PYTHON_SDK_ROOT}/hook_utils.py
  ${SPARK_PYTHON_SDK_ROOT}/android_utils.py
  ${SPARK_PYTHON_SDK_ROOT}/file_utils.py
  ${SPARK_PYTHON_SDK_ROOT}/elyx.py
  ${SPARK_PYTHON_SDK_ROOT}/requests.py
  ${SPARK_PYTHON_SDK_ROOT}/yaml.py
  ${SPARK_PYTHON_SDK_ROOT}/spark_compat.py
  ${SPARK_PYTHON_SDK_ROOT}/ui/__init__.py
  ${SPARK_PYTHON_SDK_ROOT}/ui/settings.py
  ${SPARK_PYTHON_SDK_ROOT}/ui/bulletin.py
  ${SPARK_PYTHON_SDK_ROOT}/ui/alert.py
  ${SPARK_PYTHON_SDK_ROOT}/org/__init__.py
  ${SPARK_PYTHON_SDK_ROOT}/org/telegram/__init__.py
  ${SPARK_PYTHON_SDK_ROOT}/org/telegram/messenger/__init__.py
)

set(SPARK_GENERATED_SDK_FILES "")
if(SPARK_ENABLE_PLUGINS)
  if(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(SPARK_SDK_OUTPUT_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/spark_sdk")
  else()
    set(SPARK_SDK_OUTPUT_DIR "${CMAKE_BINARY_DIR}/spark_sdk")
  endif()
  foreach(sdk_file IN LISTS SPARK_PYTHON_SDK_FILES)
    get_filename_component(sdk_name "${sdk_file}" NAME)
    get_filename_component(sdk_dir "${sdk_file}" DIRECTORY)
    file(RELATIVE_PATH sdk_rel "${SPARK_PYTHON_SDK_ROOT}" "${sdk_dir}")
    if(sdk_rel STREQUAL "")
      set(sdk_target "${SPARK_SDK_OUTPUT_DIR}/${sdk_name}")
      set(sdk_label "${sdk_name}")
    else()
      set(sdk_target "${SPARK_SDK_OUTPUT_DIR}/${sdk_rel}/${sdk_name}")
      set(sdk_label "${sdk_rel}/${sdk_name}")
    endif()
    get_filename_component(sdk_target_dir "${sdk_target}" DIRECTORY)
    add_custom_command(
      OUTPUT "${sdk_target}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${sdk_target_dir}"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
              "${sdk_file}" "${sdk_target}"
      DEPENDS "${sdk_file}"
      COMMENT "Spark: staging ${sdk_label}"
      VERBATIM)
    list(APPEND SPARK_GENERATED_SDK_FILES "${sdk_target}")
  endforeach()
  add_custom_target(spark_python_sdk ALL
    DEPENDS ${SPARK_GENERATED_SDK_FILES})
endif()

set(SPARK_ALL_SOURCES
  ${SPARK_CORE_HEADERS}
  ${SPARK_CORE_SOURCES}
  ${SPARK_PYTHON_SDK_FILES}
)
