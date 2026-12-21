-- The Word module: .docx documents, laid out on their own pages. A shared
-- library the app loads with dlopen the first time one is opened. The
-- package's XML is read with libxml2 (zlib unpacks it, in DocumentCore),
-- styles and lists are worked out here, and the text is laid out with Pango
-- and drawn with cairo, all from the system. Pictures are decoded with stb.
-- Only the DocumentModule_* functions are exported.
Project = {
	name = "DOCXModule",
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
