-- The Excel module: .xlsx workbooks. A shared library the app loads with
-- dlopen the first time one is opened. It compiles in the Word module's
-- package reader, XML helpers, charts and picture decoding (stb) and the
-- PowerPoint module's shapes, reads sheets with a scanner of its own (they
-- can hold millions of cells) and the rest with libxml2, and draws with
-- cairo, the text laid out with Pango. Only the DocumentModule_* functions
-- are exported.
Project = {
	name = "XLSXModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Pictures.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.h",
	},

	includedirs = {
		"src",
		"${WORKSPACEDIR}/Modules/DOCX/src",
		"${WORKSPACEDIR}/Modules/PPTX/src",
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
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
