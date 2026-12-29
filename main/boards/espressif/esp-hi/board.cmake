# The board now uses the normal LCD/ROMFS UI, including activation codes.
# Keep the obsolete AAF implementation out of the production source list.
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/boards/espressif/esp-hi/emoji_display.cc"
    PROPERTIES HEADER_FILE_ONLY TRUE)
