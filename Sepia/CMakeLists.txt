add_executable(Sepia)

set_property(TARGET Sepia PROPERTY CXX_STANDARD 20)
target_sources(Sepia PRIVATE
src/Sepia/Annotation/AnnotationStore.cpp
src/Sepia/Core/Entrypoint.cpp
src/Sepia/Core/Frames.cpp
src/Sepia/Core/SingleInstance.cpp
src/Sepia/Document/ModuleLoader.cpp
src/Sepia/Document/RecentDocuments.cpp
src/Sepia/Document/Recovery.cpp
src/Sepia/Layer/SepiaLayer.cpp
src/Sepia/UI/FileDialog.cpp
src/Sepia/UI/Formats.cpp
src/Sepia/UI/ImageFile.cpp
src/Sepia/UI/OCR.cpp
src/Sepia/UI/OpenUri.cpp
src/Sepia/UI/Printing.cpp
src/Sepia/UI/TextFonts.cpp
src/Sepia/UI/Widgets.cpp
src/Sepia/View/CombineDialog.cpp
src/Sepia/View/DocumentView.cpp
src/Sepia/View/DocumentViewAnnotations.cpp
src/Sepia/View/DocumentViewExport.cpp
src/Sepia/View/DocumentViewFlow.cpp
src/Sepia/View/DocumentViewForms.cpp
src/Sepia/View/DocumentViewItems.cpp
src/Sepia/View/DocumentViewNavigation.cpp
src/Sepia/View/DocumentViewNotes.cpp
src/Sepia/View/DocumentViewOCR.cpp
src/Sepia/View/DocumentViewRedact.cpp
src/Sepia/View/DocumentViewShapes.cpp
src/Sepia/View/DocumentViewSign.cpp
src/Sepia/View/DocumentViewToolbar.cpp
src/Sepia/View/GridView.cpp
src/Sepia/View/GridViewArrange.cpp
src/Sepia/View/GridViewEdit.cpp
src/Sepia/View/PageCache.cpp
src/Sepia/View/PageRanges.cpp
src/Sepia/View/PageSidebar.cpp
src/Sepia/View/RenderWorker.cpp
src/Sepia/View/SignatureDialog.cpp
src/Sepia/View/StartPage.cpp
src/Sepia/View/TemplateGallery.cpp
src/Sepia/View/TextSelection.cpp
src/Sepia/Annotation/Annotation.h
src/Sepia/Annotation/AnnotationStore.h
src/Sepia/Core/Frames.h
src/Sepia/Core/SingleInstance.h
src/Sepia/Document/ModuleLoader.h
src/Sepia/Document/RecentDocuments.h
src/Sepia/Document/Recovery.h
src/Sepia/Layer/SepiaLayer.h
src/Sepia/UI/FileDialog.h
src/Sepia/UI/Formats.h
src/Sepia/UI/IconFont.h
src/Sepia/UI/OpenUri.h
src/Sepia/UI/ImageFile.h
src/Sepia/UI/OCR.h
src/Sepia/UI/Printing.h
src/Sepia/UI/TextFonts.h
src/Sepia/UI/Widgets.h
src/Sepia/View/CombineDialog.h
src/Sepia/View/DocumentView.h
src/Sepia/View/GridView.h
src/Sepia/View/PageCache.h
src/Sepia/View/PageLayout.h
src/Sepia/View/PageRanges.h
src/Sepia/View/PageSidebar.h
src/Sepia/View/RenderWorker.h
src/Sepia/View/SignatureDialog.h
src/Sepia/View/StartPage.h
src/Sepia/View/TemplateGallery.h
src/Sepia/View/TextSelection.h
)

target_include_directories(Sepia PRIVATE
src
vendor
${PROJECT_SOURCE_DIR}/DocumentCore/src
${PROJECT_SOURCE_DIR}/Ferret/Ferret/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/glfw/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/spdlog/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/glm
${PROJECT_SOURCE_DIR}/Ferret/vendor/imgui
${PROJECT_SOURCE_DIR}/Ferret/vendor/stb
${PROJECT_SOURCE_DIR}/vendor/nativefiledialog-extended/src/include
)

target_link_libraries(Sepia
Ferret
DocumentCore
nfd
z
)



