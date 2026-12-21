-- The PDF format module. A shared library the app loads with dlopen the first
-- time a PDF is opened, so the PDF code and Poppler cost nothing until
-- then. Poppler (poppler-cpp, from the system) renders; qpdf (from the
-- system) reads a file's highlights and notes, so the viewer can draw them
-- itself, show what they say beside the page, and hide them; and its links
-- and table of contents, which Poppler's C++ API doesn't give.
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
		"qpdf",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
