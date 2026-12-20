add_executable(FerretApp)

set_property(TARGET FerretApp PROPERTY CXX_STANDARD 20)
target_sources(FerretApp PRIVATE
src/FerretApp/Core/Entrypoint.cpp
src/FerretApp/Layer/FerretLayer.cpp
src/FerretApp/Layer/FerretLayer.h
)

target_include_directories(FerretApp PRIVATE
src
${PROJECT_SOURCE_DIR}/Ferret/Ferret/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/glfw/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/spdlog/include
${PROJECT_SOURCE_DIR}/Ferret/vendor/glm
${PROJECT_SOURCE_DIR}/Ferret/vendor/imgui
)

target_link_libraries(FerretApp
Ferret
)



