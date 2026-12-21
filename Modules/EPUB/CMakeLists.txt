add_library(EPUBModule SHARED)

set_property(TARGET EPUBModule PROPERTY CXX_STANDARD 20)
target_sources(EPUBModule PRIVATE
src/EPUB/Book.cpp
src/EPUB/Content.cpp
src/EPUB/Css.cpp
src/EPUB/EPUBDocument.cpp
src/EPUB/Exports.cpp
src/EPUB/Pictures.cpp
src/EPUB/Zip.cpp
src/EPUB/Book.h
src/EPUB/Content.h
src/EPUB/Css.h
src/EPUB/EPUBDocument.h
src/EPUB/Zip.h
)

target_include_directories(EPUBModule PRIVATE
src
${PROJECT_SOURCE_DIR}/DocumentCore/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/stb
/usr/include/libxml2
/usr/include/pango-1.0
/usr/include/cairo
/usr/include/harfbuzz
/usr/include/freetype2
/usr/include/librsvg-2.0
/usr/include/gdk-pixbuf-2.0
/usr/include/glib-2.0
/usr/lib/glib-2.0/include
/usr/lib/x86_64-linux-gnu/glib-2.0/include
/usr/lib64/glib-2.0/include
)

target_link_libraries(EPUBModule
DocumentCore
xml2
rsvg-2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
z
)

target_compile_options(EPUBModule PRIVATE
-fPIC
-fvisibility=hidden
)



