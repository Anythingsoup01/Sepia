Workspace = {
    name = "DocumentViewer",

    -- The first one is used when no build type is given.
    configurations = { "Debug", "Release" },
}

External = { path = "Ferret", ignore_prebuild_files = true }
External = "DocumentCore"
External = "Modules/PDF"
External = "Modules/PDFEdit"
External = "Modules/Image"
External = "Modules/EPUB"
External = "Modules/EPUBEdit"
External = { path = "vendor/nativefiledialog-extended", ignore_prebuild_files = true }
External = "DocumentViewer"
