execute_process(COMMAND "${PROGRAM}" --self-test --plugin "${PLUGIN}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Model/engine integration failed: ${output} ${errors}")
endif()
string(JSON result GET "${output}" status)
string(JSON device GET "${output}" deviceOpened)
string(JSON gain GET "${output}" gainRatio)
string(JSON undo GET "${output}" undoMaximumSampleDifference)
string(JSON plugin GET "${output}" pluginRatio)
string(JSON restored GET "${output}" reloadedPluginRatio)
string(JSON samples GET "${output}" renderSamples)
string(JSON source_rate GET "${output}" sourceSampleRateHz)
string(JSON output_rate GET "${output}" sampleRateHz)
if(NOT result STREQUAL "passed" OR device OR NOT samples EQUAL 96000
   OR NOT source_rate EQUAL 44100 OR NOT output_rate EQUAL 48000
   OR gain LESS 0.499 OR gain GREATER 0.503 OR undo GREATER 0.00001
   OR plugin LESS 0.248 OR plugin GREATER 0.252 OR restored LESS 0.248 OR restored GREATER 0.252)
    message(FATAL_ERROR "Model, undo, saved plugin state and rendered audio disagree: ${output}")
endif()
execute_process(COMMAND "${PROGRAM}" --unknown RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 2)
    message(FATAL_ERROR "Invalid probe arguments must be rejected")
endif()
