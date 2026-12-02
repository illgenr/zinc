option(ZINC_NUSPELL_USE_QT "Use Qt6::Core instead of ICU in vendored Nuspell" ON)

if(ZINC_NUSPELL_USE_QT)
    if(NOT TARGET Qt6::Core)
        find_package(Qt6 REQUIRED COMPONENTS Core)
    endif()
else()
    # Homebrew's icu4c is keg-only; without a hint FindICU picks up the macOS SDK
    # headers, which ship without linkable ICU libraries.
    if(APPLE AND NOT ICU_ROOT AND NOT DEFINED ENV{ICU_ROOT})
        find_program(ZINC_BREW_EXECUTABLE brew)
        if(ZINC_BREW_EXECUTABLE)
            execute_process(
                COMMAND "${ZINC_BREW_EXECUTABLE}" --prefix icu4c
                OUTPUT_VARIABLE ZINC_BREW_ICU_PREFIX
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
                RESULT_VARIABLE ZINC_BREW_ICU_RESULT
            )
            if(ZINC_BREW_ICU_RESULT EQUAL 0 AND IS_DIRECTORY "${ZINC_BREW_ICU_PREFIX}/lib")
                set(ICU_ROOT "${ZINC_BREW_ICU_PREFIX}")
            endif()
        endif()
    endif()
    # MinGW: look for a MinGW ICU build on every drive (<D>:/code/icu-mingw64,
    # <D>:/icu-mingw64), after any directories listed in ZINC_ICU_SEARCH_PATHS.
    if(MINGW AND NOT ICU_ROOT AND NOT DEFINED ENV{ICU_ROOT})
        include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ZincFindMingwIcu.cmake")
        set(ZINC_ICU_SEARCH_PATHS "" CACHE STRING
            "Extra MinGW ICU install prefixes to try before the default locations")
        zinc_mingw_icu_candidates(_zinc_icu_default_candidates
            DRIVES C D E F G H I J K L M N O P Q R S T U V W X Y Z)
        zinc_find_mingw_icu_root(_zinc_icu_found
            CANDIDATES ${ZINC_ICU_SEARCH_PATHS} ${_zinc_icu_default_candidates})
        if(_zinc_icu_found)
            message(STATUS "Using MinGW ICU at ${_zinc_icu_found} (set ICU_ROOT to override)")
            set(ICU_ROOT "${_zinc_icu_found}")
        endif()
    endif()
    find_package(ICU 60 REQUIRED COMPONENTS uc data)
endif()
add_library(zinc_nuspell STATIC
    src/nuspell/aff_data.cxx
    src/nuspell/checker.cxx
    src/nuspell/suggester.cxx
    src/nuspell/dictionary.cxx
    src/nuspell/finder.cxx
    src/nuspell/utils.cxx
)
include(GenerateExportHeader)
generate_export_header(zinc_nuspell BASE_NAME nuspell)
set_target_properties(zinc_nuspell PROPERTIES AUTOMOC OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(zinc_nuspell PUBLIC src ${CMAKE_CURRENT_BINARY_DIR})
target_compile_definitions(zinc_nuspell PUBLIC NUSPELL_STATIC_DEFINE)
if(ZINC_NUSPELL_USE_QT)
    target_compile_definitions(zinc_nuspell PUBLIC NUSPELL_USE_QT=1)
    target_link_libraries(zinc_nuspell PUBLIC Qt6::Core)
else()
    target_link_libraries(zinc_nuspell PUBLIC ICU::uc ICU::data)
endif()
