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
find_package(ICU 60 REQUIRED COMPONENTS uc data)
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
target_link_libraries(zinc_nuspell PUBLIC ICU::uc ICU::data)
