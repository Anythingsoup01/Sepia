-- The pictures module: PNG, JPEG, GIF, BMP, TGA, TIFF (each page), WebP,
-- HEIC/AVIF and SVG, one picture to a page. A shared library the app loads
-- with dlopen the first time a picture is opened. stb_image (in the module)
-- reads the common kinds; libtiff, libwebp, libheif and librsvg (from the
-- system) the rest. Only the DocumentModule_* functions are exported.
Project = {
	name = "ImageModule",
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
		-- librsvg's headers include GLib's and cairo's. GLib keeps one header
		-- in a folder of its own that's somewhere else on each distribution:
		-- Arch, Debian and Ubuntu, Fedora.
		"/usr/include/librsvg-2.0",
		"/usr/include/gdk-pixbuf-2.0",
		"/usr/include/cairo",
		"/usr/include/glib-2.0",
		"/usr/lib/glib-2.0/include",
		"/usr/lib/x86_64-linux-gnu/glib-2.0/include",
		"/usr/lib64/glib-2.0/include",
	},

	links = {
		"DocumentCore",
		"tiff",
		"webp",
		"webpdemux",
		"heif",
		"rsvg-2",
		"cairo",
		"gobject-2.0",
		"glib-2.0",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
