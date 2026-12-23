add_executable(SepiaStress)

set_property(TARGET SepiaStress PROPERTY CXX_STANDARD 20)
target_sources(SepiaStress PRIVATE
src/Stress.cpp
)

target_include_directories(SepiaStress PRIVATE
${PROJECT_SOURCE_DIR}/DocumentCore/src
)

target_link_libraries(SepiaStress
DocumentCore
dl
)



