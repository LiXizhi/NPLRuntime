if(NOT CONFIG STREQUAL "Release" OR NOT IS_DIRECTORY "${DESTINATION}")
    return()
endif()

message(STATUS "Deploying Release client runtime to ${DESTINATION}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${RUNTIME_FILES} "${DESTINATION}"
    RESULT_VARIABLE copy_result)
if(NOT copy_result EQUAL 0)
    message(FATAL_ERROR "Could not deploy the Release client runtime to ${DESTINATION}")
endif()
