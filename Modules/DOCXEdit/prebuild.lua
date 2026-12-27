-- The Word edit module. A shared library the app loads with dlopen only when
-- a Word document is opened for editing. It compiles the view module's
-- reader and layout in, keeps the document's XML parts parsed (libxml2) and
-- edits them in place, and writes the package back out (zlib, in
-- DocumentCore), copying every part it didn't change as it was. Only the
-- DocumentModule_* functions are exported.
Project = {
	name = "DOCXEditModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/ChartMake.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/ChartMake.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Content.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Content.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/DOCXDocument.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/DOCXDocument.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Layout.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Numbering.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Numbering.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Paginate.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Pictures.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Render.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Units.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.h",
	},

	includedirs = {
		"src",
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
