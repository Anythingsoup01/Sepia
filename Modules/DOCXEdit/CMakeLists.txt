add_library(DOCXEditModule SHARED)

set_property(TARGET DOCXEditModule PROPERTY CXX_STANDARD 20)
target_sources(DOCXEditModule PRIVATE
src/DOCXEdit/DOCXEditModule.cpp
src/DOCXEdit/DOCXTemplates.cpp
src/DOCXEdit/EditChart.cpp
src/DOCXEdit/EditContents.cpp
src/DOCXEdit/EditDocument.cpp
src/DOCXEdit/EditFormat.cpp
src/DOCXEdit/EditLinks.cpp
src/DOCXEdit/EditNotes.cpp
src/DOCXEdit/EditPicture.cpp
src/DOCXEdit/EditReview.cpp
src/DOCXEdit/EditSection.cpp
src/DOCXEdit/EditTable.cpp
src/DOCXEdit/EditText.cpp
src/DOCXEdit/Wml.cpp
src/DOCXEdit/DOCXEditDocument.h
src/DOCXEdit/DOCXTemplates.h
src/DOCXEdit/EditDocument.h
src/DOCXEdit/Wml.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Chart.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/ChartMake.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/ChartMake.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Content.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Content.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/DOCXDocument.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/DOCXDocument.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Layout.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Numbering.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Numbering.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Package.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Paginate.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Pictures.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Render.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Styles.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Units.h
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.cpp
${PROJECT_SOURCE_DIR}/Modules/DOCX/src/DOCX/Xml.h
)

target_include_directories(DOCXEditModule PRIVATE
src
${PROJECT_SOURCE_DIR}/Modules/DOCX/src
${PROJECT_SOURCE_DIR}/DocumentCore/src
${PROJECT_SOURCE_DIR}/Ferret/vendor/stb
/usr/include/libxml2
/usr/include/pango-1.0
/usr/include/cairo
/usr/include/harfbuzz
/usr/include/freetype2
/usr/include/glib-2.0
/usr/lib/glib-2.0/include
/usr/lib/x86_64-linux-gnu/glib-2.0/include
/usr/lib64/glib-2.0/include
)

target_link_libraries(DOCXEditModule
DocumentCore
xml2
pangocairo-1.0
pango-1.0
cairo
gobject-2.0
glib-2.0
z
)

target_compile_options(DOCXEditModule PRIVATE
-fPIC
-fvisibility=hidden
)



