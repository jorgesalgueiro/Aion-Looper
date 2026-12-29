# SPDX-License-Identifier: AGPL-3.0-only
# Opt-in development build overlay. Configure a separate build tree with:
#   cmake -S <source> -B <dev-build> -G "Visual Studio 17 2022" -A x64 \
#     -DCMAKE_PROJECT_INCLUDE=<source>/cmake/DevBuildOverlay.cmake \
#     -DAION_DEV_FAST_BUILD=ON ...
# Production builds do not include this file, keep their normal Release objects,
# targets, test names, flags and protected CMakeLists.txt unchanged.
function(aion_dev_apply_overlay)
    if(NOT AION_DEV_FAST_BUILD)
        return()
    endif()
    get_property(_applied GLOBAL PROPERTY AION_DEV_FAST_OVERLAY_APPLIED)
    if(_applied)
        return()
    endif()
    set_property(GLOBAL PROPERTY AION_DEV_FAST_OVERLAY_APPLIED TRUE)
    set(_root "${CMAKE_SOURCE_DIR}")
    set(_pch "${_root}/cmake/DevPrecompiledHeader.h")

    if(AION_DEV_SPLIT_TESTS AND TARGET aion_dusk_processor_tests)
        target_compile_definitions(aion_dusk_processor_tests PRIVATE
            AION_PROCESSOR_TESTS_SPLIT_UNITS=1
            AION_LOAD_PROCESSOR_EMBEDDED=1
            AION_PROJECT_SAVE_TESTS_EMBEDDED=1
            AION_MASTER_RECORD_TESTS_EMBEDDED=1
            AION_SAMPLER_PROCESSOR_TESTS_EMBEDDED=1)
        target_sources(aion_dusk_processor_tests PRIVATE
            "${_root}/tests/LoadProcessorTests.cpp"
            "${_root}/tests/ProjectSaveTests.cpp"
            "${_root}/tests/MasterRecordTests.cpp"
            "${_root}/tests/HostedInstrumentTests.cpp"
            "${_root}/tests/SamplerProcessorTests.cpp")
        if(AION_DEV_PCH)
            target_precompile_headers(aion_dusk_processor_tests PRIVATE "${_pch}")
        endif()
    endif()

    if(AION_DEV_SEPARATE_HOSTED_EFFECTS AND TARGET AionLooper)
        target_compile_definitions(AionLooper PRIVATE AION_SEPARATE_HOSTED_EFFECTS_UNIT=1)
        target_sources(AionLooper PRIVATE "${_root}/source/plugin/ProcessorHostedEffects.cpp")
    endif()

    if(AION_DEV_PCH AND TARGET AionLooper)
        target_precompile_headers(AionLooper PRIVATE "${_pch}")
        get_target_property(_sources AionLooper SOURCES)
        foreach(_source IN LISTS _sources)
            if(NOT _source MATCHES "(^|/)source/")
                set_source_files_properties("${_source}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
            endif()
        endforeach()
        # JUCE module sources arrive through INTERFACE_SOURCES and generated
        # wrapper sources live in the build tree; keep PCH only on project
        # source/ translation units.
        set(_pch_excluded)
        if(DEFINED juce_SOURCE_DIR AND juce_SOURCE_DIR)
            file(GLOB_RECURSE _juce_pch_excluded "${juce_SOURCE_DIR}/modules/*.cpp"
                 "${juce_SOURCE_DIR}/modules/*.c")
            list(APPEND _pch_excluded ${_juce_pch_excluded})
        endif()
        file(GLOB_RECURSE _generated_pch_excluded "${CMAKE_BINARY_DIR}/generated/*.cpp")
        list(APPEND _pch_excluded ${_generated_pch_excluded})
        if(_pch_excluded)
            set_source_files_properties(${_pch_excluded}
                PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
        endif()
    endif()
endfunction()

option(AION_DEV_FAST_BUILD "Enable opt-in incremental development build overlay" OFF)
option(AION_DEV_SPLIT_TESTS "Compile embedded processor suites as separate development units" ON)
option(AION_DEV_SEPARATE_HOSTED_EFFECTS "Compile hosted-effect implementation as a separate development unit" ON)
option(AION_DEV_PCH "Use the isolated JUCE development precompiled header" ON)
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL aion_dev_apply_overlay)
