add_library(EPUBEditModule SHARED)

set_property(TARGET EPUBEditModule PROPERTY CXX_STANDARD 20)
target_sources(EPUBEditModule PRIVATE
src/EPUBEdit/Dom.cpp
src/EPUBEdit/EPUBEditModule.cpp
src/EPUBEdit/EditBook.cpp
src/EPUBEdit/EditPackage.cpp
src/EPUBEdit/EditText.cpp
src/EPUBEdit/Dom.h
src/EPUBEdit/EPUBEditDocument.h
src/EPUBEdit/EditBook.h
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Book.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Book.h
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Content.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Content.h
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Css.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Css.h
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/EPUBDocument.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/EPUBDocument.h
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Pictures.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Zip.cpp
${PROJECT_SOURCE_DIR}/Modules/EPUB/src/EPUB/Zip.h
)

target_include_directories(EPUBEditModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/EPUB/src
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

target_link_libraries(EPUBEditModule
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

target_compile_options(EPUBEditModule PRIVATE
-fPIC
-fvisibility=hidden
)



