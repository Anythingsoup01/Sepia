add_library(PDFEditModule SHARED)

set_property(TARGET PDFEditModule PROPERTY CXX_STANDARD 20)
target_sources(PDFEditModule PRIVATE
src/PDFEdit/PDFEditDocument.cpp
src/PDFEdit/PDFEditModule.cpp
src/PDFEdit/PDFForms.cpp
src/PDFEdit/PDFPageItems.cpp
src/PDFEdit/PDFPageText.cpp
src/PDFEdit/PDFRedact.cpp
src/PDFEdit/PDFTemplates.cpp
src/PDFEdit/PDFText.cpp
src/PDFEdit/PDFTextLayer.cpp
src/PDFEdit/PDFEditDocument.h
src/PDFEdit/PDFEditModule.h
src/PDFEdit/PDFForms.h
src/PDFEdit/PDFPageItems.h
src/PDFEdit/PDFPageText.h
src/PDFEdit/PDFRedact.h
src/PDFEdit/PDFTemplates.h
src/PDFEdit/PDFText.h
src/PDFEdit/PDFTextLayer.h
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFDocument.cpp
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFDocument.h
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFAnnotations.cpp
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFAnnotations.h
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFGeometry.h
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFLinks.cpp
${PROJECT_SOURCE_DIR}/Modules/PDF/src/PDF/PDFLinks.h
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



