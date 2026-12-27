add_library(DOCXModule SHARED)

set_property(TARGET DOCXModule PROPERTY CXX_STANDARD 20)
target_sources(DOCXModule PRIVATE
src/DOCX/Chart.cpp
src/DOCX/ChartMake.cpp
src/DOCX/Content.cpp
src/DOCX/DOCXDocument.cpp
src/DOCX/Exports.cpp
src/DOCX/Layout.cpp
src/DOCX/Numbering.cpp
src/DOCX/Package.cpp
src/DOCX/Paginate.cpp
src/DOCX/Pictures.cpp
src/DOCX/Render.cpp
src/DOCX/Styles.cpp
src/DOCX/Xml.cpp
src/DOCX/Chart.h
src/DOCX/ChartMake.h
src/DOCX/Content.h
src/DOCX/DOCXDocument.h
src/DOCX/Numbering.h
src/DOCX/Package.h
src/DOCX/Styles.h
src/DOCX/Units.h
src/DOCX/Xml.h
)

target_include_directories(DOCXModule PRIVATE
src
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

target_link_libraries(DOCXModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
)

target_compile_options(DOCXModule PRIVATE
-fPIC
-fvisibility=hidden
)



