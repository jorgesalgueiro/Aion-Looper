# CI-only registration of the split core_realtime_contract suites. Include with
# -DCMAKE_PROJECT_INCLUDE=<source>/cmake/CoreRealtimeSuites.cmake. Normal local
# builds keep their original single core_realtime_contract test.
get_property(_aion_core_suites_included GLOBAL PROPERTY AION_CORE_SUITES_INCLUDED)
if(_aion_core_suites_included)
    return()
endif()
set_property(GLOBAL PROPERTY AION_CORE_SUITES_INCLUDED TRUE)

set(AION_CORE_REALTIME_SUITE_NAMES
    suite_01
    suite_02
    suite_03
    suite_04
    suite_05
    suite_06
    suite_07
    suite_08
)
set_property(GLOBAL PROPERTY AION_CORE_REALTIME_SUITE_NAMES "${AION_CORE_REALTIME_SUITE_NAMES}")

function(_aion_register_core_realtime_suites)
    if(NOT TARGET aion_core_tests)
        message(FATAL_ERROR "aion_core_tests target missing while registering core realtime suites")
    endif()
    get_property(_suites GLOBAL PROPERTY AION_CORE_REALTIME_SUITE_NAMES)
    foreach(_suite IN LISTS _suites)
        add_test(NAME "core_realtime_contract_suite_${_suite}"
            COMMAND aion_core_tests --suite "${_suite}")
    endforeach()
    add_test(NAME core_realtime_contract_suite_inventory
        COMMAND aion_core_tests --verify-suites ${_suites})
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _aion_register_core_realtime_suites)
