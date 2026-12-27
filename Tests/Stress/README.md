# Stress test

Times what Sepia does with very large documents, in every format it opens,
using the same modules the app loads.

## 1. Make the files

```sh
python3 Tests/Stress/generate.py --out stress-files
```

Needs Python 3 and Pillow. For each format there are three kinds of file:

| Kind | What | PDF | EPUB | Word | PowerPoint | Excel | Pictures |
|------|------|-----|------|------|------------|-------|----------|
| A | many pages of ordinary content | 2000 pages | 200 chapters (~4000 pages) | ~1200 pages | 1000 slides of bullets | 100 000 rows of 10 columns | 1000-page TIFF |
| B | a few pages packed full | 5 pages | 1 packed chapter (~30 pages) | 6 packed pages | 5 packed slides | 300 packed rows | one 12000×12000 PNG; an SVG of 200 000 shapes |
| C | many pages packed full | 1000 pages | 120 packed chapters (~3800 pages) | 600 packed pages | 500 packed slides | 10 sheets of 10 000 packed rows | 300-page TIFF of large colour scans |

(EPUB pages depend on the window, so their counts are what the stress test
lays them out to.)

"Ordinary" is book-like: headings, paragraphs of 11 pt text, a picture or
small table now and then, footnotes (Word), an outline (PDF). "Packed" is
type at 4–5 pt in columns, tables of hundreds of numbers, charts of hundreds
of shapes, and several pictures to a page; a packed slide has forty shapes
of tiny text, a table and three pictures; a packed row has forty columns of
formatted, filled and bordered numbers, some with formulas.

`--scale 0.1` makes everything a tenth the size, for a quick run. `--only
docx,pdf` and `--kinds A,C` make some of them. The same arguments always
give the same files.

## 2. Run the timings

```sh
cmake --build build-release --target SepiaStress   # and the modules, if not built
build-release/Tests/Stress/SepiaStress --csv results.csv stress-files/*
```

Each file runs in a process of its own (a crash or a file over `--timeout`
seconds is reported, and the run goes on), and is timed for:

- **view**: opening, every page's size, rendering pages (`--pages N` for N
  spread through the document instead of all), reading their text, the
  outline, peak memory; for Excel also drawing a screenful of each sheet at
  twenty places, and finding a text in every cell
- **edit** (PDF, EPUB, Word, PowerPoint, Excel): opening for editing; for all but
  PDF, typing
  a character at a time at the start, middle and end (`--typing N`), with the
  caret's page rendered after each as the app does, deleting, undoing; saving
  a copy, as autosave does. For Excel, cells are typed in instead, then a sum
  of the whole sheet is added and one of its cells changed (`sum_ms` and
  `recalculate_ms` in the CSV)

Use the Release build for numbers to compare: the Debug build (`build/`) is
several times slower. `--modules DIR` tests other module builds.
