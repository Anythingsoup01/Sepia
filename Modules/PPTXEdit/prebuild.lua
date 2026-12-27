-- The PowerPoint edit module. A shared library the app loads with dlopen
-- only when a presentation is made new or opened for editing. It compiles
-- the view module's reader and drawing in, and writes the package back out
-- (zlib, in DocumentCore), copying every part it didn't change. It makes
-- new presentations from templates, and edits the text, shapes,
-- tables, charts and notes of slides. Only the DocumentModule_* functions are exported.
Project = {
	name = "PPTXEditModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Drawing.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Drawing.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/PPTXDocument.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/PPTXDocument.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Slide.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Table.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Text.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/ChartMake.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/ChartMake.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Pictures.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.h",
	},

	includedirs = {
		"src",
		"${WORKSPACEDIR}/Modules/PPTX/src",
		"${WORKSPACEDIR}/Modules/DOCX/src",
		"${WORKSPACEDIR}/DocumentCore/src",
		"${WORKSPACEDIR}/Ferret/vendor/stb",
		"/usr/include/libxml2",
		"/usr/include/pango-1.0",
		"/usr/include/cairo",
		"/usr/include/harfbuzz",
		"/usr/include/freetype2",
		-- GLib keeps one header in a folder that's somewhere else on each
		-- distribution: Arch, Debian and Ubuntu, Fedora.
		"/usr/include/glib-2.0",
		"/usr/lib/glib-2.0/include",
		"/usr/lib/x86_64-linux-gnu/glib-2.0/include",
		"/usr/lib64/glib-2.0/include",
	},

	links = {
		"DocumentCore",
		"xml2",
		"pangocairo-1.0",
		"pango-1.0",
		"cairo",
		"gobject-2.0",
		"glib-2.0",
		"z",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
