-- The interface shared by the app and every document module. It holds no
-- format code. AnnotationFile uses nlohmann-json (header only, from the
-- system), so modules don't depend on how Ferret's yaml-cpp is built. Fonts
-- uses fontconfig and Zip uses zlib (both from the system). Built with -fPIC
-- because the modules (shared libraries) link it too.
Project = {
	name = "DocumentCore",
	language = "C++",
	dialect = "20",
	kind = "StaticLib",

	files = {
		"src/**.cpp",
		"src/**.h",
	},

	includedirs = {
		"src",
	},

	links = {
		"fontconfig",
		"z",
	},

	flags = "-fPIC",
}
