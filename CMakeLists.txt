cmake_minimum_required(VERSION 3.20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
project(Sepia LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
set(PREBUILD_CONFIGURATIONS Debug Release)
get_property(PREBUILD_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(PREBUILD_MULTI_CONFIG)
set(CMAKE_CONFIGURATION_TYPES ${PREBUILD_CONFIGURATIONS})
elseif(NOT CMAKE_BUILD_TYPE)
set(CMAKE_BUILD_TYPE Debug)
elseif(NOT CMAKE_BUILD_TYPE IN_LIST PREBUILD_CONFIGURATIONS)
message(FATAL_ERROR "Unknown configuration ${CMAKE_BUILD_TYPE}, expected one of: ${PREBUILD_CONFIGURATIONS}")
endif()
endif()

add_subdirectory(Ferret)

add_subdirectory(DocumentCore)

add_subdirectory(Modules/PDF)

add_subdirectory(Modules/PDFEdit)

add_subdirectory(Modules/Image)

add_subdirectory(Modules/EPUB)

add_subdirectory(Modules/EPUBEdit)

add_subdirectory(Modules/DOCX)

add_subdirectory(Modules/DOCXEdit)

add_subdirectory(Modules/PPTX)

add_subdirectory(Modules/PPTXEdit)
add_subdirectory(Modules/XLSXEdit)

add_subdirectory(Modules/XLSX)

add_subdirectory(vendor/nativefiledialog-extended)

add_subdirectory(Sepia)

add_subdirectory(Tests/Stress)

