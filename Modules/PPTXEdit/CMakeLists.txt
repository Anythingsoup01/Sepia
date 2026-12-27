add_library(PPTXEditModule SHARED)

set_property(TARGET PPTXEditModule PROPERTY CXX_STANDARD 20)
target_sources(PPTXEditModule PRIVATE
src/PPTXEdit/Nodes.cpp
src/PPTXEdit/PPTXEditModule.cpp
src/PPTXEdit/PPTXTemplates.cpp
src/PPTXEdit/SlideDeck.cpp
src/PPTXEdit/SlideEdit.cpp
src/PPTXEdit/SlideInsert.cpp
src/PPTXEdit/SlideNotes.cpp
src/PPTXEdit/SlideShapes.cpp
src/PPTXEdit/SlideTable.cpp
src/PPTXEdit/SlideText.cpp
src/PPTXEdit/Nodes.h
src/PPTXEdit/PPTXEditDocument.h
src/PPTXEdit/PPTXTemplates.h
src/PPTXEdit/SlideDeck.h
src/PPTXEdit/SlideShapes.h
src/PPTXEdit/SlideText.h
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Drawing.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Drawing.h
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Geometry.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Geometry.h
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/PPTXDocument.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/PPTXDocument.h
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Slide.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Table.cpp
${PROJECT_SOURCE_DIR}/Modules/PPTX/src/PPTX/Text.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/ChartMake.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/ChartMake.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Pictures.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.h
)

target_include_directories(PPTXEditModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/PPTX/src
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

target_link_libraries(PPTXEditModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
z
)

target_compile_options(PPTXEditModule PRIVATE
-fPIC
-fvisibility=hidden
)



