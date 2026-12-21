add_library(PDFModule SHARED)

set_property(TARGET PDFModule PROPERTY CXX_STANDARD 20)
target_sources(PDFModule PRIVATE
src/PDF/PDFAnnotations.cpp
src/PDF/PDFDocument.cpp
src/PDF/PDFLinks.cpp
src/PDF/PDFModule.cpp
src/PDF/PDFAnnotations.h
src/PDF/PDFDocument.h
src/PDF/PDFGeometry.h
src/PDF/PDFLinks.h
src/PDF/PDFModule.h
)

target_include_directories(PDFModule PRIVATE
src
${PROJECT_SOURCE_DIR}/DocumentCore/src
)

target_link_libraries(PDFModule
DocumentCore
poppler-cpp
qpdf
)

target_compile_options(PDFModule PRIVATE
-fPIC
-fvisibility=hidden
)



