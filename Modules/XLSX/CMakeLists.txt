add_library(XLSXModule SHARED)

set_property(TARGET XLSXModule PROPERTY CXX_STANDARD 20)
target_sources(XLSXModule PRIVATE
src/XLSX/Calculate.cpp
src/XLSX/Dates.cpp
src/XLSX/Exports.cpp
src/XLSX/FormulaParse.cpp
src/XLSX/FunctionList.cpp
src/XLSX/Functions.cpp
src/XLSX/Input.cpp
src/XLSX/Looks.cpp
src/XLSX/Lookups.cpp
src/XLSX/Money.cpp
src/XLSX/NumberFormat.cpp
src/XLSX/Objects.cpp
src/XLSX/Pages.cpp
src/XLSX/Render.cpp
src/XLSX/Rules.cpp
src/XLSX/SheetExtras.cpp
src/XLSX/SheetReader.cpp
src/XLSX/Statistics.cpp
src/XLSX/Texts.cpp
src/XLSX/Workbook.cpp
src/XLSX/XLSXDocument.cpp
src/XLSX/Calculate.h
src/XLSX/Formula.h
src/XLSX/FunctionHelp.h
src/XLSX/Nodes.h
src/XLSX/SheetScan.h
src/XLSX/NumberFormat.h
src/XLSX/Workbook.h
src/XLSX/XLSXDocument.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Pictures.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.h
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Geometry.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Geometry.h
)

target_include_directories(XLSXModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/DOCX/src
${PROJECT_SOURCE_DIR}/Modules/PPTX/src
${PROJECT_SOURCE_DIR}/DocumentCore/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/stb
/usr/include/libxml2
/usr/include/pango-1.0
/usr/include/cairo
/usr/include/harfbuzz
/usr/include/freetype2
/usr/include/glib-2.0
/usr/lib/glib-2.0/include
/usr/lib/x86_64-linux-gnu/glib-2.0/include
/usr/lib64/glib-2.0/include
)

target_link_libraries(XLSXModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
)

target_compile_options(XLSXModule PRIVATE
-fPIC
-fvisibility=hidden
)



