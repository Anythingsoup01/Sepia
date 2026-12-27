add_library(XLSXEditModule SHARED)

set_property(TARGET XLSXEditModule PROPERTY CXX_STANDARD 20)
target_sources(XLSXEditModule PRIVATE
src/XLSXEdit/Arrange.cpp
src/XLSXEdit/BookWriter.cpp
src/XLSXEdit/CellEdit.cpp
src/XLSXEdit/ChartEdit.cpp
src/XLSXEdit/Format.cpp
src/XLSXEdit/Moves.cpp
src/XLSXEdit/ObjectEdit.cpp
src/XLSXEdit/Parts.cpp
src/XLSXEdit/PivotMake.cpp
src/XLSXEdit/Reshape.cpp
src/XLSXEdit/SheetWriter.cpp
src/XLSXEdit/SlicerEdit.cpp
src/XLSXEdit/XLSXEditModule.cpp
src/XLSXEdit/XLSXTemplates.cpp
src/XLSXEdit/BookWriter.h
src/XLSXEdit/CellEdit.h
src/XLSXEdit/ChartEdit.h
src/XLSXEdit/Moves.h
src/XLSXEdit/Parts.h
src/XLSXEdit/PivotMake.h
src/XLSXEdit/SheetWriter.h
src/XLSXEdit/XLSXEditDocument.h
src/XLSXEdit/XLSXTemplates.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Calculate.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Dates.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/FormulaParse.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/FunctionList.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Functions.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Input.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Looks.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Lookups.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Money.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/NumberFormat.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Objects.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Pages.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Render.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Rules.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/SheetExtras.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/SheetReader.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Statistics.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Texts.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Workbook.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/XLSXDocument.cpp
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Calculate.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Formula.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/FunctionHelp.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Nodes.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/SheetScan.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/NumberFormat.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/Workbook.h
${PROJECT_SOURCE_DIR}/Modules/XLSX/src/XLSX/XLSXDocument.h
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

target_include_directories(XLSXEditModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/XLSX/src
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

target_link_libraries(XLSXEditModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
z
)

target_compile_options(XLSXEditModule PRIVATE
-fPIC
-fvisibility=hidden
)



