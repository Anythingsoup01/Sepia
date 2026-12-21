-- The EPUB edit module. A shared library the app loads with dlopen only when
-- an e-book is opened for editing. It compiles the view module's reader and
-- layout in, keeps the book's XHTML files parsed (libxml2) and edits them,
-- and writes the book back out (zlib). Only the DocumentModule_* functions
-- are exported.
Project = {
	name = "EPUBEditModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Book.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Book.h",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Content.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Content.h",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Css.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Css.h",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/EPUBDocument.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/EPUBDocument.h",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Pictures.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Zip.cpp",
		"${WORKSPACEDIR}/Modules/EPUB/src/EPUB/Zip.h",
	},

	includedirs = {
		"src",
		"${WORKSPACEDIR}/Modules/EPUB/src",
		"${WORKSPACEDIR}/DocumentCore/src",
		"${WORKSPACEDIR}/Ferret/vendor/stb",
		"/usr/include/libxml2",
		"/usr/include/pango-1.0",
		"/usr/include/cairo",
		"/usr/include/harfbuzz",
		"/usr/include/freetype2",
		"/usr/include/librsvg-2.0",
		"/usr/include/gdk-pixbuf-2.0",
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
		"rsvg-2",
		"pangocairo-1.0",
		"pango-1.0",
		"cairo",
		"gobject-2.0",
		"glib-2.0",
		"z",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
