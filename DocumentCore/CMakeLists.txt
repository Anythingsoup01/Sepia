add_library(DocumentCore STATIC)

set_property(TARGET DocumentCore PROPERTY CXX_STANDARD 20)
target_sources(DocumentCore PRIVATE
src/DocumentCore/Document.cpp
src/DocumentCore/Document.h
src/DocumentCore/Module.h
)

target_include_directories(DocumentCore PRIVATE
src
)

target_compile_options(DocumentCore PRIVATE
-fPIC
)



