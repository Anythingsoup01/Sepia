-- The PDF edit module. A shared library the app loads with dlopen only when a
-- PDF is reopened for editing, so editing code costs nothing while viewing.
-- It compiles the view module's PDFDocument in for pages and text (and its
-- annotation reading and writing), and adds
-- the editing side, which uses qpdf (from the system) to change and write
-- PDFs, and HarfBuzz (from the system) to lay out text in system fonts and
-- embed subsets of them. Only the DocumentModule_* functions are exported.
Project = {
	name = "PDFEditModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFDocument.cpp",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFDocument.h",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFAnnotations.cpp",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFAnnotations.h",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFGeometry.h",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFLinks.cpp",
		"${WORKSPACEDIR}/Modules/PDF/src/PDF/PDFLinks.h",
	},

	includedirs = {
		"src",
		"vendor",
		"${WORKSPACEDIR}/Modules/PDF/src",
		"${WORKSPACEDIR}/DocumentCore/src",
	},

	links = {
		"DocumentCore",
		"poppler-cpp",
		"qpdf",
		"harfbuzz",
		"harfbuzz-subset",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
