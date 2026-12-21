add_library(ImageModule SHARED)

set_property(TARGET ImageModule PROPERTY CXX_STANDARD 20)
target_sources(ImageModule PRIVATE
src/Image/ImageDocument.cpp
src/Image/Picture.cpp
src/Image/ImageDocument.h
src/Image/Picture.h
)

target_include_directories(ImageModule PRIVATE
src
${PROJECT_SOURCE_DIR}/DocumentCore/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/stb
/usr/include/librsvg-2.0
/usr/include/gdk-pixbuf-2.0
/usr/include/cairo
/usr/include/glib-2.0
/usr/lib/glib-2.0/include
/usr/lib/x86_64-linux-gnu/glib-2.0/include
/usr/lib64/glib-2.0/include
)

target_link_libraries(ImageModule
DocumentCore
tiff
webp
webpdemux
heif
rsvg-2
cairo
gobject-2.0
glib-2.0
)

target_compile_options(ImageModule PRIVATE
-fPIC
-fvisibility=hidden
)



