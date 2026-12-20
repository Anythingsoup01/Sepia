-- The PDF format module. A shared library the app loads with dlopen the first
-- time a PDF is opened, so the PDF code and Poppler cost nothing until
-- then. Poppler (poppler-cpp, from the system) is linked only here.
-- Only the DocumentModule_* functions are exported.
Project = {
	name = "PDFModule",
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
	},

	links = {
		"DocumentCore",
		"poppler-cpp",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
