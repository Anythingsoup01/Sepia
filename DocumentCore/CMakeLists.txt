add_library(DocumentCore STATIC)

set_property(TARGET DocumentCore PROPERTY CXX_STANDARD 20)
target_sources(DocumentCore PRIVATE
src/DocumentCore/AnnotationFile.cpp
src/DocumentCore/Document.cpp
src/DocumentCore/Fonts.cpp
src/DocumentCore/Grid.cpp
src/DocumentCore/Zip.cpp
src/DocumentCore/Annotation.h
src/DocumentCore/AnnotationFile.h
src/DocumentCore/AnnotationShapes.h
src/DocumentCore/Document.h
src/DocumentCore/Edit.h
src/DocumentCore/FlowText.h
src/DocumentCore/Fonts.h
src/DocumentCore/Form.h
src/DocumentCore/Geometry.h
src/DocumentCore/Grid.h
src/DocumentCore/Module.h
src/DocumentCore/PageItem.h
src/DocumentCore/Zip.h
)

target_include_directories(DocumentCore PRIVATE
src
)

target_link_libraries(DocumentCore
fontconfig
z
)

target_compile_options(DocumentCore PRIVATE
-fPIC
)



