Workspace = {
    name = "Sepia",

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
External = "Modules/DOCX"
External = "Modules/DOCXEdit"
External = "Modules/PPTX"
External = "Modules/PPTXEdit"
External = "Modules/XLSX"
External = "Modules/XLSXEdit"
External = { path = "vendor/nativefiledialog-extended", ignore_prebuild_files = true }
External = "Sepia"
External = "Tests/Stress"
