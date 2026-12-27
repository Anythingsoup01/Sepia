# Stress test results

## 2026-12-22, e0c0dc5, Release build

`SepiaStress --pages 40` on the files `generate.py` makes at scale 1, on
the development machine (render scale 1.5; times in ms unless marked).

| File | Pages | Open | First page | Render avg | Typing avg (worst) | Undo | Save | Peak memory |
|------|------:|-----:|-----------:|-----------:|-------------------:|-----:|-----:|------------:|
| pdf-A many pages | 2000 | 80 | 45 | 17 | – | – | 38 | 56 MB |
| pdf-B few packed | 5 | 1 | 61 | 34 | – | – | 2 | 51 MB |
| pdf-C many packed | 1000 | 45 | 58 | 28 | – | – | 48 | 92 MB |
| epub-A many pages | 4079 | 335 | 4 | 1.4 | 0.5 (0.6) | 0.8 | 5 | 105 MB |
| epub-B few packed | 32 | 65 | 5 | 3.2 | 6.1 (11) | 6 | 7 | 62 MB |
| epub-C many packed | 3778 | 1622 | 6 | 3.5 | 6.1 (13) | 15 | 37 | 342 MB |
| docx-A many pages | 1176 | 1117 | 7 | 3.0 | 28 (53) | **1002** | 197 | 160 MB |
| docx-B few packed | 6 | 88 | 27 | 15 | 4.8 (11) | 36 | 6 | 70 MB |
| docx-C many packed | 601 | **5347** | 27 | 15 | **992 (1394)** | **4521** | 787 | **2.7 GB** |
| image-A 1000-page TIFF | 1000 | 51 | 48 | 51 | – | – | – | 116 MB |
| image-B 12000² PNG | 1 | 1360 | **3564** | – | – | – | – | **3.7 GB** |
| image-B 200 000-shape SVG | 1 | 1018 | **12068** | – | – | – | – | 658 MB |
| image-C 300 colour scans | 300 | 462 | 383 | **434** | – | – | – | 589 MB |

No crashes, failures or timeouts.

### PowerPoint (stage 5, before its commit)

Run the same way when the PowerPoint view module was added (no edit module
yet, so no typing, Undo or Save). Render times are for whole slides;
"text" is reading the words of the first 40 slides.

| File | Slides | Open | First page | Render avg | Text | Peak memory |
|------|-------:|-----:|-----------:|-----------:|-----:|------------:|
| pptx-A many slides | 1000 | 3.6 | 54 | 2.7 | 37 | 49 MB |
| pptx-B few packed | 5 | 0.3 | 65 | 22 | 57 | 51 MB |
| pptx-C many packed | 500 | 1.9 | 66 | 12 | 516 | 53 MB |

Slides are read when they're drawn (a few kept parsed), so opening doesn't
grow with the slide count. The first page's time is mostly fonts loading.

### PowerPoint, editing text (2026-12-27, stage 6)

`--pages 5 --typing 20`, Release build. The worst keystroke is the first,
when fonts load.

| File | Slides | Open to edit | Typing avg (worst) | Undo | Save | Peak memory |
|------|-------:|-------------:|-------------------:|-----:|-----:|------------:|
| pptx-A many slides | 1000 | 36 | 1.1 (43) | 0.1 | 4.5 | 49 MB |
| pptx-B few packed | 5 | 3.1 | 5.4 (55) | 0.5 | 0.1 | 51 MB |
| pptx-C many packed | 500 | 230 | 5.2 (49) | 0.6 | 5.8 | 55 MB |

### Excel, viewing (2026-12-27, stage 7)

`--pages 40`, Release build. A screen is 1536×1024 pixels of cells; finding
is for a text that isn't there, so it reads every cell.

| File | Cells | Open | A screen avg (worst) | Find | Printed page avg | Peak memory |
|------|------:|-----:|---------------------:|-----:|-----------------:|------------:|
| xlsx-A many rows | 1 000 000 | 340 | 5.9 (8.0) | 459 | 5.1 | 110 MB |
| xlsx-B few packed | 12 000 | 41 | 3.5 (5.4) | 5 | 1.4 | 48 MB |
| xlsx-C many packed | 4 000 000 | 1590 | 3.6 (17) | 1623 | 3.0 | 257 MB |

### Excel, typing in cells (2026-12-27, stage 7)

`--pages 2`, Release build. Typing is one cell put in and everything that
depends on it worked out again; the slowest is the first, which finds out
what depends on what. The sum is of the whole first sheet, then worked out
again after changing one of its cells.

| File | Cells | Open | Typing avg (worst) | Sum | Again | Empty a column | Save | Peak memory |
|------|------:|-----:|-------------------:|----:|------:|---------------:|-----:|------------:|
| xlsx-A many rows | 1 000 000 | 346 | 0.0 (0.5) | 14 | 7.4 | 64 | 1017 | 182 MB |
| xlsx-B few packed | 12 000 | 39 | 0.0 (1.3) | 0.2 | 0.1 | 0.3 | 12 | 43 MB |
| xlsx-C many packed | 4 000 000 | 1644 | 8.6 (507) | 3.3 | 1.6 | 11 | 512 | 636 MB |

### Excel, rows, sheets and sorting (2026-12-27, stage 7)

Optimised build, milliseconds, on the first sheet. (A's sheets have 100 000
rows of 10 columns; C's depend on one another, so formulas are followed
through all 4 000 000 cells.)

| File | Insert a row | Delete a row | Insert a column | Sort | Fill 5000 rows | Bold 20 000 cells | Copy the sheet | Save |
|------|-------------:|-------------:|----------------:|-----:|---------------:|------------------:|---------------:|-----:|
| xlsx-A many rows | 6 | 4 | 58 | 845 (1 000 000 cells) | 5 | 9 | 23 | 1442 |
| xlsx-C many packed | 1133 | 549 | 565 | 298 (260 000 cells) | 16 | 22 | 550 | 1017 |

### Worth fixing

- **Word, many packed pages (tables):** each keystroke takes about a
  second and Undo four and a half; opening takes five seconds and memory
  reaches 2.7 GB. Typing in ordinary Word pages is fine (28 ms), so the
  cost is in tables being laid out again on every edit, and in the
  layouts kept for them.
- **Word Undo** lays out the whole document again: 1 s at 1176 ordinary
  pages.
- **Huge pictures** are decoded at full size: 3.7 GB for a 12000² PNG.
  Decoding at the size shown (and in tiles when zoomed in) would bound it.
- **A very complex SVG** takes 12 s to draw, with nothing to show
  meanwhile.
- **Large colour scans** take about 0.4 s a page.

PDF and EPUB stay fast at every size.
