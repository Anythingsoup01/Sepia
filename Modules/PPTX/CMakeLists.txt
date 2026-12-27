add_library(PPTXModule SHARED)

set_property(TARGET PPTXModule PROPERTY CXX_STANDARD 20)
target_sources(PPTXModule PRIVATE
src/PPTX/Drawing.cpp
src/PPTX/Exports.cpp
src/PPTX/Geometry.cpp
src/PPTX/PPTXDocument.cpp
src/PPTX/Slide.cpp
src/PPTX/Table.cpp
src/PPTX/Text.cpp
src/PPTX/Drawing.h
src/PPTX/Geometry.h
src/PPTX/PPTXDocument.h
src/PPTX/PresetShapes.inc
src/PPTX/TableStyles.inc
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Pictures.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.h
)

target_include_directories(PPTXModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/DOCX/src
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

target_link_libraries(PPTXModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
)

target_compile_options(PPTXModule PRIVATE
-fPIC
-fvisibility=hidden
)



