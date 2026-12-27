-- The Excel edit module. A shared library the app loads with dlopen only
-- when a workbook is made new or opened for editing. It compiles the view
-- module's reader, formulas and drawing in, and writes the package back out
-- (zlib, in DocumentCore), changing only the cells that were edited and
-- copying every part it didn't change. It makes new workbooks from
-- templates. Only the DocumentModule_* functions are exported.
Project = {
	name = "XLSXEditModule",
	language = "C++",
	dialect = "20",
	kind = "SharedLib",

	files = {
		"src/**.cpp",
		"src/**.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Calculate.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Dates.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/FormulaParse.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Functions.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Input.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Looks.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Lookups.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Money.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/NumberFormat.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Objects.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Pages.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Render.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Rules.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/SheetExtras.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/SheetReader.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Statistics.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Texts.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Workbook.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/XLSXDocument.cpp",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Calculate.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Formula.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/FunctionHelp.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Nodes.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/SheetScan.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/NumberFormat.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/Workbook.h",
		"${WORKSPACEDIR}/Modules/XLSX/src/XLSX/XLSXDocument.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Chart.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Package.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Pictures.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Styles.h",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.cpp",
		"${WORKSPACEDIR}/Modules/DOCX/src/DOCX/Xml.h",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.cpp",
		"${WORKSPACEDIR}/Modules/PPTX/src/PPTX/Geometry.h",
	},

	includedirs = {
		"src",
		"${WORKSPACEDIR}/Modules/XLSX/src",
		"${WORKSPACEDIR}/Modules/DOCX/src",
		"${WORKSPACEDIR}/Modules/PPTX/src",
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
		"z",
	},

	flags = { "-fPIC", "-fvisibility=hidden" },
}
