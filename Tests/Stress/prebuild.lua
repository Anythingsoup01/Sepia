-- The stress test: SepiaStress opens documents with the app's own modules
-- and times opening, rendering, reading text, typing, undo and saving, one
-- file at a time in a process of its own. generate.py makes the files to
-- test with: many ordinary pages, a few packed pages, and many packed pages,
-- for every format. See Tests/Stress/README.md.
Project = {
	name = "SepiaStress",
	language = "C++",
	dialect = "20",
	kind = "ConsoleApp",

	files = {
		"src/**.cpp",
	},

	includedirs = {
		"${WORKSPACEDIR}/DocumentCore/src",
	},

	links = {
		"DocumentCore",
		"dl",
	},
}
