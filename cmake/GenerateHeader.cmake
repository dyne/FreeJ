execute_process(
    COMMAND ${EMULATOR} "${GENERATOR}"
    OUTPUT_FILE "${OUTPUT}.tmp"
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    file(REMOVE "${OUTPUT}.tmp")
    message(FATAL_ERROR "Could not generate ${OUTPUT}: ${result}")
endif()
file(RENAME "${OUTPUT}.tmp" "${OUTPUT}")
