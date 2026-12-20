add_executable(DocumentViewer)

set_property(TARGET DocumentViewer PROPERTY CXX_STANDARD 20)
target_sources(DocumentViewer PRIVATE
src/DocumentViewer/Core/Entrypoint.cpp
src/DocumentViewer/Layer/DocumentViewerLayer.cpp
src/DocumentViewer/Layer/DocumentViewerLayer.h
)

target_include_directories(DocumentViewer PRIVATE
src
${PROJECT_SOURCE_DIR}/Ferret/Ferret/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/glfw/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/spdlog/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/glm
${PROJECT_SOURCE_DIR}/Ferret/vendor/imgui
)

target_link_libraries(DocumentViewer
Ferret
)



