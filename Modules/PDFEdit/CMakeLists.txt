add_library(PDFEditModule SHARED)

set_property(TARGET PDFEditModule PROPERTY CXX_STANDARD 20)
target_sources(PDFEditModule PRIVATE
src/PDFEdit/PDFAnnotations.cpp
src/PDFEdit/PDFEditDocument.cpp
src/PDFEdit/PDFForms.cpp
src/PDFEdit/PDFPageItems.cpp
src/PDFEdit/PDFPageText.cpp
src/PDFEdit/PDFText.cpp
src/PDFEdit/PDFEditModule.cpp
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFDocument.cpp
src/PDFEdit/PDFAnnotations.h
src/PDFEdit/PDFEditDocument.h
src/PDFEdit/PDFForms.h
src/PDFEdit/PDFGeometry.h
src/PDFEdit/PDFPageItems.h
src/PDFEdit/PDFPageText.h
src/PDFEdit/PDFText.h
src/PDFEdit/PDFEditModule.h
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFDocument.h
)

target_include_directories(PDFEditModule PRIVATE
src
vendor
${PROJECT_SOURCE_DIR}/Modules/PDF/src
${PROJECT_SOURCE_DIR}/DocumentCore/src
)

target_link_libraries(PDFEditModule
DocumentCore
poppler-cpp
qpdf
harfbuzz
harfbuzz-subset
)

target_compile_options(PDFEditModule PRIVATE
-fPIC
-fvisibility=hidden
)



