-- The EPUB module: e-books, laid out on book-sized pages. A shared library
-- the app loads with dlopen the first time a book is opened. The book's
-- XHTML is read with libxml2, turned into paragraphs, headings, lists and
-- pictures (with simple CSS), laid out with Pango and drawn with cairo (SVG
-- pictures with librsvg), all from the system; zlib unpacks the book.
-- Only the DocumentModule_* functions are exported.
Project = {
	name = "EPUBModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
	},

	includedirs = {
		"src",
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
