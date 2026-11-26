cmake_minimum_required(VERSION 3.25)

project(AyotbiSoundTouch LANGUAGES CXX)

if(NOT DEFINED ayotbi_soundtouch_source)
    set(ayotbi_soundtouch_source "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

set(soundtouch_sources "${ayotbi_soundtouch_source}/source/SoundTouch")
add_library(ayotbi_soundtouch SHARED
    "${soundtouch_sources}/AAFilter.cpp"
    "${soundtouch_sources}/BPMDetect.cpp"
    "${soundtouch_sources}/cpu_detect_x86.cpp"
    "${soundtouch_sources}/FIFOSampleBuffer.cpp"
    "${soundtouch_sources}/FIRFilter.cpp"
    "${soundtouch_sources}/InterpolateCubic.cpp"
    "${soundtouch_sources}/InterpolateLinear.cpp"
    "${soundtouch_sources}/InterpolateShannon.cpp"
    "${soundtouch_sources}/mmx_optimized.cpp"
    "${soundtouch_sources}/PeakFinder.cpp"
    "${soundtouch_sources}/RateTransposer.cpp"
    "${soundtouch_sources}/SoundTouch.cpp"
    "${soundtouch_sources}/sse_optimized.cpp"
    "${soundtouch_sources}/TDStretch.cpp"
)
target_compile_features(ayotbi_soundtouch PRIVATE cxx_std_20)
target_include_directories(ayotbi_soundtouch SYSTEM PUBLIC "${ayotbi_soundtouch_source}/include")
set_target_properties(ayotbi_soundtouch PROPERTIES OUTPUT_NAME SoundTouch MACOSX_RPATH TRUE)
