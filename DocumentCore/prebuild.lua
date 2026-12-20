-- The interface shared by the app and every document module. It holds no
-- format code. Built with -fPIC because the modules (shared libraries) link
-- it too.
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

	flags = "-fPIC",
}
