add_executable(DocumentViewer)

set_property(TARGET DocumentViewer PROPERTY CXX_STANDARD 20)
target_sources(DocumentViewer PRIVATE
src/DocumentViewer/Annotation/AnnotationStore.cpp
src/DocumentViewer/Core/Entrypoint.cpp
src/DocumentViewer/Core/Frames.cpp
src/DocumentViewer/Core/SingleInstance.cpp
src/DocumentViewer/Document/ModuleLoader.cpp
src/DocumentViewer/Document/RecentDocuments.cpp
src/DocumentViewer/Document/Recovery.cpp
src/DocumentViewer/Layer/DocumentViewerLayer.cpp
src/DocumentViewer/UI/FileDialog.cpp
src/DocumentViewer/UI/Formats.cpp
src/DocumentViewer/UI/ImageFile.cpp
src/DocumentViewer/UI/OCR.cpp
src/DocumentViewer/UI/Printing.cpp
src/DocumentViewer/UI/TextFonts.cpp
src/DocumentViewer/UI/Widgets.cpp
src/DocumentViewer/View/CombineDialog.cpp
src/DocumentViewer/View/DocumentView.cpp
src/DocumentViewer/View/DocumentViewAnnotations.cpp
src/DocumentViewer/View/DocumentViewExport.cpp
src/DocumentViewer/View/DocumentViewFlow.cpp
src/DocumentViewer/View/DocumentViewForms.cpp
src/DocumentViewer/View/DocumentViewItems.cpp
src/DocumentViewer/View/DocumentViewNavigation.cpp
src/DocumentViewer/View/DocumentViewOCR.cpp
src/DocumentViewer/View/DocumentViewRedact.cpp
src/DocumentViewer/View/DocumentViewSign.cpp
src/DocumentViewer/View/DocumentViewToolbar.cpp
src/DocumentViewer/View/PageCache.cpp
src/DocumentViewer/View/PageRanges.cpp
src/DocumentViewer/View/PageSidebar.cpp
src/DocumentViewer/View/RenderWorker.cpp
src/DocumentViewer/View/SignatureDialog.cpp
src/DocumentViewer/View/StartPage.cpp
src/DocumentViewer/View/TemplateGallery.cpp
src/DocumentViewer/View/TextSelection.cpp
src/DocumentViewer/Annotation/Annotation.h
src/DocumentViewer/Annotation/AnnotationStore.h
src/DocumentViewer/Core/Frames.h
src/DocumentViewer/Core/SingleInstance.h
src/DocumentViewer/Document/ModuleLoader.h
src/DocumentViewer/Document/RecentDocuments.h
src/DocumentViewer/Document/Recovery.h
src/DocumentViewer/Layer/DocumentViewerLayer.h
src/DocumentViewer/UI/FileDialog.h
src/DocumentViewer/UI/Formats.h
src/DocumentViewer/UI/IconFont.h
src/DocumentViewer/UI/ImageFile.h
src/DocumentViewer/UI/OCR.h
src/DocumentViewer/UI/Printing.h
src/DocumentViewer/UI/TextFonts.h
src/DocumentViewer/UI/Widgets.h
src/DocumentViewer/View/CombineDialog.h
src/DocumentViewer/View/DocumentView.h
src/DocumentViewer/View/PageCache.h
src/DocumentViewer/View/PageLayout.h
src/DocumentViewer/View/PageRanges.h
src/DocumentViewer/View/PageSidebar.h
src/DocumentViewer/View/RenderWorker.h
src/DocumentViewer/View/SignatureDialog.h
src/DocumentViewer/View/StartPage.h
src/DocumentViewer/View/TemplateGallery.h
src/DocumentViewer/View/TextSelection.h
)

target_include_directories(DocumentViewer PRIVATE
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

target_link_libraries(DocumentViewer
Ferret
DocumentCore
nfd
z
)



