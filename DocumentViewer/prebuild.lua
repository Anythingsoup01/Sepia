Project = {
	name = "DocumentViewer",
	language = "C++",
	dialect = "20",
	kind = "ConsoleApp",

	files = {
		"src/**.cpp",
		"src/**.h",
	},

	includedirs = {
		"src",
		"vendor",
		"${WORKSPACEDIR}/DocumentCore/src",
		"${WORKSPACEDIR}/Ferret/Ferret/src",
		"${WORKSPACEDIR}/Ferret/vendor/glfw/include",
		"${WORKSPACEDIR}/Ferret/vendor/spdlog/include",
		"${WORKSPACEDIR}/Ferret/vendor/glm",
		"${WORKSPACEDIR}/Ferret/vendor/imgui",
		"${WORKSPACEDIR}/Ferret/vendor/stb",
		"${WORKSPACEDIR}/vendor/nativefiledialog-extended/src/include",
	},

	links = {
		"Ferret",
		"DocumentCore",
		"nfd",
		"z", -- zlib, from the system: thumbnails and exported pages are PNGs
	},
}
