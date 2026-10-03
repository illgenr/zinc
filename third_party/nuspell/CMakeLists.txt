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
