function(xiaoling_resource_options output_dir args_var depends_var)
    set(resource_args)
    set(resource_depends)

    if(CONFIG_PARTITION_TABLE_CUSTOM_FILENAME STREQUAL "partitions/v2/4m_voice_lcd.csv")
        set(COMPACT_EMOJI_DIR "${CMAKE_CURRENT_BINARY_DIR}/compact_emoji")
        file(GLOB_RECURSE COMPACT_EMOJI_SOURCES
            "${PROJECT_DIR}/main/resource/assets/emoji/*")
        add_custom_command(OUTPUT "${COMPACT_EMOJI_DIR}/emoji.json"
            COMMAND "${PYTHON}" "${PROJECT_DIR}/scripts/prepare_compact_emoji.py"
                    --source "${PROJECT_DIR}/main/resource/assets/emoji"
                    --output "${COMPACT_EMOJI_DIR}" --step 3
            DEPENDS ${COMPACT_EMOJI_SOURCES} "${PROJECT_DIR}/scripts/prepare_compact_emoji.py"
            VERBATIM)
        set(XIAOLING_RESOURCE_EMOJI_DIR "${COMPACT_EMOJI_DIR}")
        set(XIAOLING_RESOURCE_EMOJI_DEPENDS "${COMPACT_EMOJI_DIR}/emoji.json")
    endif()

    if(XIAOLING_RESOURCE_EMOJI_DIR)
        list(APPEND resource_args --emoji-dir "${XIAOLING_RESOURCE_EMOJI_DIR}")
        list(APPEND resource_depends ${XIAOLING_RESOURCE_EMOJI_DEPENDS})
    endif()

    # The 4 MB LCD layout has room for the 1bpp font only.
    set(resource_font)
    set(resource_budget "default")
    set(resource_flash "${CONFIG_ESPTOOLPY_FLASHSIZE}")
    if(NOT resource_flash)
        set(resource_flash "unknown")
    endif()
    set(resource_psram "none")
    if(CONFIG_SPIRAM_MODE_OCT)
        set(resource_psram "octal")
    elseif(CONFIG_SPIRAM_MODE_HEX)
        set(resource_psram "hex")
    elseif(CONFIG_SPIRAM_MODE_QUAD)
        set(resource_psram "quad")
    elseif(CONFIG_SPIRAM)
        set(resource_psram "enabled")
    endif()
    if(NOT CONFIG_SPIRAM OR CONFIG_ESPTOOLPY_FLASHSIZE_4MB)
        set(resource_font "font_puhui_14_1")
        set(resource_budget "compact")
    elseif(CONFIG_ESPTOOLPY_FLASHSIZE_8MB)
        set(resource_font "font_puhui_16_4")
        set(resource_budget "psram-8mb-flash")
    endif()

    if(resource_font)
        set(font_source "${XIAOZHI_FONTS_PATH}/src/${resource_font}.c")
        string(REPLACE "font_puhui_" "font_puhui_common_" font_filename "${resource_font}")
        set(font_file "${output_dir}/${font_filename}.bin")
        add_custom_command(OUTPUT "${font_file}"
            COMMAND "${PYTHON}" "${PROJECT_DIR}/scripts/convert_lvgl_c_font.py"
                    "${font_source}" "${font_file}"
            DEPENDS "${font_source}" "${PROJECT_DIR}/scripts/convert_lvgl_c_font.py"
            VERBATIM)
        list(APPEND resource_args --font-file "${font_file}")
        list(APPEND resource_depends "${font_file}")
    endif()

    if(XIAOLING_RESOURCE_OMIT_LOCALES)
        list(APPEND resource_args --omit-locales)
    endif()

    if(XIAOLING_RESOURCE_ONLY_RESPAK)
        list(APPEND resource_args --only-respak)
    endif()

    if(XIAOLING_RESOURCE_EMOJI_DIR)
        message(STATUS "Resource budget: ${resource_budget} (flash=${resource_flash}, psram=${resource_psram}); emoji source: ${XIAOLING_RESOURCE_EMOJI_DIR}")
    else()
        message(STATUS "Resource budget: ${resource_budget} (flash=${resource_flash}, psram=${resource_psram})")
    endif()
    set(${args_var} "${resource_args}" PARENT_SCOPE)
    set(${depends_var} "${resource_depends}" PARENT_SCOPE)
endfunction()
