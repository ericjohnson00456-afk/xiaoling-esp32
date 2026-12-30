# Keep clean builds (including CI) independent of any user's pairing file.
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/pairing.h")
    execute_process(
        COMMAND "${PYTHON}" "${PROJECT_DIR}/scripts/mac_voice/pair.py"
        RESULT_VARIABLE MAC_PAIR_RESULT)
    if(NOT MAC_PAIR_RESULT EQUAL 0)
        message(FATAL_ERROR "Could not create the local Mac pairing marker")
    endif()
endif()
