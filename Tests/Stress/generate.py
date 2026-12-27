#!/usr/bin/env python3
"""Makes stress-test documents for every format Sepia opens.

For each format there are three kinds:
  A  many pages of ordinary content (book-like text, a picture now and then)
  B  a few pages packed full (tiny type, big tables, many shapes and pictures)
  C  many pages packed full (B's pages, over and over)

Formats: PDF, EPUB, Word (.docx), PowerPoint (.pptx), Excel (.xlsx) and pictures (multi-page TIFF; one huge
PNG; an SVG of very many shapes). Everything is written by this script with
Python's standard library, plus Pillow for the pictures.

    python3 Tests/Stress/generate.py [--out DIR] [--scale S] [--only pdf,epub,docx,pptx,xlsx,image] [--kinds A,B,C]

--scale multiplies every page count (0.1 for a quick run, 2 for a harder
one). The files are deterministic: the same arguments give the same bytes.
Then run the timings with:  build/Tests/Stress/SepiaStress DIR/*
"""

import argparse
import io
import os
import random
import struct
import sys
import time
import zipfile
import zlib

WORDS = (
    "lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor "
    "incididunt ut labore et dolore magna aliqua enim ad minim veniam quis nostrud "
    "exercitation ullamco laboris nisi aliquip ex ea commodo consequat duis aute irure "
    "in reprehenderit voluptate velit esse cillum fugiat nulla pariatur excepteur sint "
    "occaecat cupidatat non proident sunt culpa qui officia deserunt mollit anim id est "
    "laborum curabitur pretium tincidunt lacus nulla gravida orci a odio nullam varius "
    "turpis et commodo pharetra est eros bibendum elit nec luctus magna felis sollicitudin "
    "mauris integer in mauris eu nibh euismod gravida duis ac tellus et risus vulputate"
).split()


def sentence(rng, words=None):
    n = words or rng.randint(8, 22)
    s = " ".join(rng.choice(WORDS) for _ in range(n))
    return s[0].upper() + s[1:] + rng.choice(".....?!;")[0]


def paragraph(rng, sentences=None):
    return " ".join(sentence(rng) for _ in range(sentences or rng.randint(3, 7)))


def number(rng):
    return f"{rng.uniform(-99999, 99999):,.2f}"


def esc(text):
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


# ---------------------------------------------------------------------------
# Pictures, shared by the formats that hold them


def png_bytes(width, height, seed, detail=True):
    """A deterministic picture: gradients with shapes, or a noisy texture."""
    from PIL import Image, ImageDraw

    rng = random.Random(seed)
    img = Image.new("RGB", (width, height))
    px = img.load()
    a, b = rng.randint(0, 255), rng.randint(0, 255)
    step = max(1, (width * height) // 400000)  # Gradients by blocks when large
    if step == 1:
        for y in range(height):
            for x in range(width):
                px[x, y] = ((x * 255 // width) ^ a, (y * 255 // height) ^ b, (x + y) & 255)
    else:
        small = Image.new("RGB", (max(1, width // 8), max(1, height // 8)))
        sp = small.load()
        for y in range(small.height):
            for x in range(small.width):
                sp[x, y] = ((x * 255 // small.width) ^ a, (y * 255 // small.height) ^ b, (x + y) & 255)
        img = small.resize((width, height))
    draw = ImageDraw.Draw(img)
    for _ in range(40 if detail else 6):
        x0, y0 = rng.randrange(width), rng.randrange(height)
        x1, y1 = x0 + rng.randint(4, max(5, width // 4)), y0 + rng.randint(4, max(5, height // 4))
        colour = tuple(rng.randrange(256) for _ in range(3))
        (draw.ellipse if rng.random() < 0.5 else draw.rectangle)((x0, y0, x1, y1), outline=colour, width=3)
    out = io.BytesIO()
    img.save(out, "PNG", optimize=False)
    return out.getvalue(), img


# ---------------------------------------------------------------------------
# PDF: written object by object, text in the standard fonts (no embedding)


class Pdf:
    def __init__(self):
        self.objects = []  # bytes of each object, numbered from 1

    def add(self, body):
        self.objects.append(body)
        return len(self.objects)

    def reserve(self):
        self.objects.append(None)
        return len(self.objects)

    def set(self, number, body):
        self.objects[number - 1] = body

    def stream(self, data, extra=b""):
        packed = zlib.compress(data, 6)
        return self.add(b"<< /Length %d /Filter /FlateDecode %s >>\nstream\n" % (len(packed), extra)
                        + packed + b"\nendstream")

    def write(self, path, root):
        out = io.BytesIO()
        out.write(b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n")
        offsets = []
        for i, body in enumerate(self.objects, 1):
            offsets.append(out.tell())
            out.write(b"%d 0 obj\n" % i + body + b"\nendobj\n")
        xref = out.tell()
        out.write(b"xref\n0 %d\n0000000000 65535 f \n" % (len(self.objects) + 1))
        for o in offsets:
            out.write(b"%010d 00000 n \n" % o)
        out.write(b"trailer\n<< /Size %d /Root %d 0 R >>\nstartxref\n%d\n%%%%EOF\n"
                  % (len(self.objects) + 1, root, xref))
        with open(path, "wb") as f:
            f.write(out.getvalue())


def pdf_text(s):
    return s.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)").encode("latin-1", "replace")


def wrap(text, chars):
    lines, line = [], ""
    for word in text.split():
        if line and len(line) + 1 + len(word) > chars:
            lines.append(line)
            line = word
        else:
            line = f"{line} {word}" if line else word
    if line:
        lines.append(line)
    return lines


def make_pdf(path, pages, dense, seed):
    rng = random.Random(seed)
    pdf = Pdf()
    catalog, tree = pdf.reserve(), pdf.reserve()
    regular = pdf.add(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>")
    bold = pdf.add(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>")
    mono = pdf.add(b"<< /Type /Font /Subtype /Type1 /BaseFont /Courier /Encoding /WinAnsiEncoding >>")
    # A few pictures, shared between pages as real documents share logos.
    pictures = []
    for k in range(4 if dense else 2):
        _, img = png_bytes(320, 240, seed * 31 + k)
        raw = img.tobytes()
        pictures.append(pdf.stream(raw, b"/Type /XObject /Subtype /Image /Width 320 /Height 240 "
                                        b"/ColorSpace /DeviceRGB /BitsPerComponent 8"))
    kids, outline_items = [], []
    for n in range(pages):
        ops = []
        if not dense:
            # A book page: a heading every few pages, ~500 words in 11 pt.
            y = 740
            if n % 8 == 0:
                ops.append(b"BT /F2 18 Tf 72 %d Td (%s) Tj ET" % (y, pdf_text(f"Chapter {n // 8 + 1}")))
                y -= 36
            if n % 11 == 5:
                ops.append(b"q 200 0 0 150 206 %d cm /Im0 Do Q" % (y - 150))
                y -= 170
            while y > 80:
                for line in wrap(paragraph(rng), 92):
                    if y <= 80:
                        break
                    ops.append(b"BT /F1 11 Tf 72 %d Td (%s) Tj ET" % (y, pdf_text(line)))
                    y -= 14
                y -= 8
            ops.append(b"BT /F1 9 Tf 300 40 Td (%d) Tj ET" % (n + 1))
        else:
            # Packed: three columns of 4.5 pt text, a table of numbers, a
            # chart of hundreds of shapes, and pictures.
            for col in range(3):
                x = 24 + col * 192
                y = 770
                ops.append(b"BT /F1 4.5 Tf 5 TL %d %d Td" % (x, y))
                for _ in range(70):
                    ops.append(b"(%s) '" % pdf_text(" ".join(rng.choice(WORDS) for _ in range(9))))
                ops.append(b"ET")
            # A 12 x 40 table with ruled cells.
            ops.append(b"0.6 w 0.5 G")
            for r in range(41):
                ops.append(b"24 %.1f m 588 %.1f l S" % (420 - r * 6.5, 420 - r * 6.5))
            for c in range(13):
                ops.append(b"%.1f 420 m %.1f 160 l S" % (24 + c * 47, 24 + c * 47))
            ops.append(b"BT /F3 4 Tf")
            for r in range(40):
                for c in range(12):
                    ops.append(b"1 0 0 1 %.1f %.1f Tm (%s) Tj" % (26 + c * 47, 415.5 - r * 6.5, pdf_text(number(rng))))
            ops.append(b"ET")
            # A chart: 400 bars and a line through them.
            for i in range(400):
                h = rng.uniform(2, 120)
                ops.append(b"%.3f %.3f %.3f rg %.2f 24 1.1 %.2f re f" % (
                    rng.random(), rng.random(), rng.random(), 24 + i * 1.41, h))
            ops.append(b"0 0 0 RG 0.4 w 24 %.2f m" % rng.uniform(30, 140))
            for i in range(1, 200):
                ops.append(b"%.2f %.2f l" % (24 + i * 2.82, rng.uniform(30, 140)))
            ops.append(b"S")
            for k in range(3):
                ops.append(b"q 60 0 0 45 %d 100 cm /Im%d Do Q" % (420 + k * 55, k % len(pictures)))
        content = pdf.stream(b"\n".join(ops))
        images = b" ".join(b"/Im%d %d 0 R" % (k, p) for k, p in enumerate(pictures))
        page = pdf.add(b"<< /Type /Page /Parent %d 0 R /MediaBox [0 0 612 792] /Contents %d 0 R "
                       b"/Resources << /Font << /F1 %d 0 R /F2 %d 0 R /F3 %d 0 R >> /XObject << %s >> >> >>"
                       % (tree, content, regular, bold, mono, images))
        kids.append(page)
        if not dense and n % 8 == 0:
            outline_items.append((f"Chapter {n // 8 + 1}", page))
    pdf.set(tree, b"<< /Type /Pages /Count %d /Kids [%s] >>" % (len(kids), b" ".join(b"%d 0 R" % k for k in kids)))
    # An outline (the contents panel), as long documents have.
    outline = b""
    if outline_items:
        top = pdf.reserve()
        numbers = [pdf.reserve() for _ in outline_items]
        for i, ((title, page), num) in enumerate(zip(outline_items, numbers)):
            links = b""
            if i > 0:
                links += b" /Prev %d 0 R" % numbers[i - 1]
            if i + 1 < len(numbers):
                links += b" /Next %d 0 R" % numbers[i + 1]
            pdf.set(num, b"<< /Title (%s) /Parent %d 0 R /Dest [%d 0 R /Fit]%s >>" % (pdf_text(title), top, page, links))
        pdf.set(top, b"<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count %d >>" % (numbers[0], numbers[-1], len(numbers)))
        outline = b" /Outlines %d 0 R" % top
    pdf.set(catalog, b"<< /Type /Catalog /Pages %d 0 R%s >>" % (tree, outline))
    pdf.write(path, catalog)


# ---------------------------------------------------------------------------
# EPUB


def make_epub(path, chapters, dense, seed):
    rng = random.Random(seed)
    files = {}
    images = []
    for k in range(6 if dense else 3):
        data, _ = png_bytes(480, 320, seed * 17 + k)
        name = f"images/picture{k}.png"
        files["OEBPS/" + name] = data
        images.append(name)
    css = ("body { font-family: serif; line-height: 1.4; margin: 0 1em; }\n"
           "h1 { font-size: 1.6em; margin: 1em 0 .5em; } h2 { font-size: 1.2em; }\n"
           "p { margin: 0 0 .6em; text-indent: 1.2em; } img { max-width: 100%; }\n"
           "table { border-collapse: collapse; width: 100%; }\n"
           "td, th { border: 1px solid #888; padding: 1px 2px; }\n"
           ".dense { font-size: 5px; line-height: 1.1; } .dense p { margin: 0; text-indent: 0; }\n"
           ".cols { column-count: 3; }\n")
    files["OEBPS/style.css"] = css.encode()
    names = []
    for c in range(chapters):
        body = [f"<h1>Chapter {c + 1}</h1>"]
        if not dense:
            # About ten screen pages of prose, a picture now and then.
            for i in range(60):
                if i % 25 == 12:
                    body.append(f'<p><img src="{images[(c + i) % len(images)]}" alt="Picture"/></p>')
                if i % 20 == 0 and i:
                    body.append(f"<h2>Section {c + 1}.{i // 20}</h2>")
                body.append(f"<p>{esc(paragraph(rng))}</p>")
        else:
            body.append('<div class="dense">')
            body.append('<div class="cols">' + "".join(f"<p>{esc(paragraph(rng, 6))}</p>" for _ in range(120)) + "</div>")
            rows = []
            for r in range(300):
                cells = "".join(f"<td>{number(rng)}</td>" for _ in range(14))
                rows.append(f"<tr><th>Row {r + 1}</th>{cells}</tr>")
            body.append("<table>" + "".join(rows) + "</table>")
            body.append("<ul>" + "".join(f"<li>{esc(sentence(rng))}<ul><li>{esc(sentence(rng))}</li></ul></li>"
                                         for _ in range(150)) + "</ul>")
            body.append("".join(f'<img src="{images[k % len(images)]}" alt="Picture" style="width:30%"/>'
                                for k in range(9)))
            body.append("</div>")
        name = f"chapter{c + 1:04d}.xhtml"
        names.append(name)
        files["OEBPS/" + name] = (
            '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE html>\n'
            '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">'
            f'<head><title>Chapter {c + 1}</title><link rel="stylesheet" href="style.css"/></head>'
            f'<body>{"".join(body)}</body></html>').encode()
    nav = "".join(f'<li><a href="{n}">Chapter {i + 1}</a></li>' for i, n in enumerate(names))
    files["OEBPS/nav.xhtml"] = (
        '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE html>\n'
        '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">'
        f'<head><title>Contents</title></head><body><nav epub:type="toc"><h1>Contents</h1><ol>{nav}</ol></nav></body></html>').encode()
    manifest = ['<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
                '<item id="css" href="style.css" media-type="text/css"/>']
    manifest += [f'<item id="c{i}" href="{n}" media-type="application/xhtml+xml"/>' for i, n in enumerate(names)]
    manifest += [f'<item id="i{i}" href="{n}" media-type="image/png"/>' for i, n in enumerate(images)]
    spine = "".join(f'<itemref idref="c{i}"/>' for i in range(len(names)))
    title = os.path.splitext(os.path.basename(path))[0]
    files["OEBPS/content.opf"] = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">'
        '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
        f'<dc:identifier id="id">urn:sepia:stress:{title}</dc:identifier><dc:title>{title}</dc:title>'
        '<dc:language>en</dc:language><dc:creator>Sepia stress test</dc:creator>'
        '<meta property="dcterms:modified">2026-01-01T00:00:00Z</meta></metadata>'
        f'<manifest>{"".join(manifest)}</manifest><spine>{spine}</spine></package>').encode()
    files["META-INF/container.xml"] = (
        '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
        '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>'
        '</rootfiles></container>').encode()
    with zipfile.ZipFile(path, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype", (2026, 1, 1, 0, 0, 0)), "application/epub+zip", zipfile.ZIP_STORED)
        for name, data in files.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)


# ---------------------------------------------------------------------------
# Word

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" ' \
    'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" ' \
    'xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" ' \
    'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" ' \
    'xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"'


def w_run(text, props=""):
    return f'<w:r>{f"<w:rPr>{props}</w:rPr>" if props else ""}<w:t xml:space="preserve">{esc(text)}</w:t></w:r>'


def w_para(runs, style=None, props=""):
    ppr = (f'<w:pStyle w:val="{style}"/>' if style else "") + props
    return f'<w:p>{f"<w:pPr>{ppr}</w:pPr>" if ppr else ""}{runs}</w:p>'


def w_picture(rid, n, cx, cy):
    return (f'<w:r><w:drawing><wp:inline><wp:extent cx="{cx}" cy="{cy}"/><wp:docPr id="{n}" name="Picture {n}"/>'
            '<a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/picture">'
            f'<pic:pic><pic:nvPicPr><pic:cNvPr id="{n}" name="Picture {n}"/><pic:cNvPicPr/></pic:nvPicPr>'
            f'<pic:blipFill><a:blip r:embed="{rid}"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>'
            f'<pic:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="{cx}" cy="{cy}"/></a:xfrm>'
            '<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic>'
            '</wp:inline></w:drawing></w:r>')


def w_table(rng, rows, cols, size):
    grid = "".join('<w:gridCol w:w="%d"/>' % (9360 // cols) for _ in range(cols))
    out = ['<w:tbl><w:tblPr><w:tblStyle w:val="TableGrid"/><w:tblW w:w="5000" w:type="pct"/>'
           '<w:tblBorders><w:top w:val="single" w:sz="4"/><w:left w:val="single" w:sz="4"/>'
           '<w:bottom w:val="single" w:sz="4"/><w:right w:val="single" w:sz="4"/>'
           '<w:insideH w:val="single" w:sz="4"/><w:insideV w:val="single" w:sz="4"/></w:tblBorders></w:tblPr>'
           f'<w:tblGrid>{grid}</w:tblGrid>']
    props = f'<w:sz w:val="{size}"/>'
    for r in range(rows):
        cells = []
        for c in range(cols):
            text = f"Item {r + 1}" if c == 0 else number(rng)
            shade = '<w:tcPr><w:shd w:val="clear" w:fill="DEEAF6"/></w:tcPr>' if r == 0 else ""
            cells.append(f'<w:tc>{shade}{w_para(w_run(text, props + ("<w:b/>" if r == 0 else "")), props="<w:spacing w:after=\"0\"/>")}</w:tc>')
        out.append(f'<w:tr>{"".join(cells)}</w:tr>')
    out.append("</w:tbl>")
    return "".join(out)


def make_docx(path, pages, dense, seed):
    rng = random.Random(seed)
    media = {}
    rels = ['<Relationship Id="rIdStyles" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>',
            '<Relationship Id="rIdFooter" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer" Target="footer1.xml"/>',
            '<Relationship Id="rIdHeader" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/header" Target="header1.xml"/>',
            '<Relationship Id="rIdNotes" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footnotes" Target="footnotes.xml"/>']
    for k in range(4 if dense else 2):
        data, _ = png_bytes(480, 320, seed * 13 + k)
        media[f"word/media/image{k + 1}.png"] = data
        rels.append(f'<Relationship Id="rIdImg{k + 1}" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/image{k + 1}.png"/>')
    body, notes = [], []
    picture = 0
    for n in range(pages):
        if not dense:
            # About a page: a heading every few pages, five paragraphs, a
            # footnote now and then, a picture or small table now and then.
            if n % 6 == 0:
                body.append(w_para(w_run(f"Chapter {n // 6 + 1}"), "Heading1"))
            for i in range(5):
                runs = w_run(paragraph(rng, 5))
                if i == 2 and n % 3 == 0:
                    nid = len(notes) + 1
                    notes.append(f'<w:footnote w:id="{nid}">{w_para("<w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr><w:footnoteRef/></w:r>" + w_run(" " + sentence(rng)), "FootnoteText")}</w:footnote>')
                    runs += f'<w:r><w:rPr><w:vertAlign w:val="superscript"/></w:rPr><w:footnoteReference w:id="{nid}"/></w:r>'
                if i == 1:
                    runs += w_run(" " + sentence(rng), "<w:b/>") + w_run(" " + sentence(rng), "<w:i/>")
                body.append(w_para(runs))
            if n % 10 == 4:
                picture += 1
                body.append(w_para(w_picture(f"rIdImg{picture % len(media) + 1}", picture, 3048000, 2032000), props='<w:jc w:val="center"/>'))
            elif n % 10 == 8:
                body.append(w_table(rng, 6, 4, 20))
        else:
            # Packed: 5 pt text in long paragraphs, a 14-column table of
            # numbers, more text, pictures in a row.
            small = '<w:sz w:val="10"/>'
            tight = '<w:spacing w:after="0" w:line="200" w:lineRule="auto"/>'
            body.append(w_para(w_run(f"Report section {n + 1}", '<w:b/><w:sz w:val="16"/>'), props=tight))
            for _ in range(10):
                body.append(w_para(w_run(paragraph(rng, 9), small), props=tight))
            body.append(w_table(rng, 34, 14, 9))
            for _ in range(6):
                body.append(w_para(w_run(paragraph(rng, 9), small), props=tight))
            runs = ""
            for k in range(4):
                picture += 1
                runs += w_picture(f"rIdImg{k % len(media) + 1}", picture, 1300000, 860000)
            body.append(w_para(runs, props=tight))
            body.append(w_para('<w:r><w:br w:type="page"/></w:r>'))
    sect = ('<w:sectPr><w:headerReference w:type="default" r:id="rIdHeader"/>'
            '<w:footerReference w:type="default" r:id="rIdFooter"/>'
            '<w:pgSz w:w="12240" w:h="15840"/>'
            + ('<w:pgMar w:top="720" w:right="720" w:bottom="720" w:left="720" w:header="360" w:footer="360"/>' if dense else
               '<w:pgMar w:top="1440" w:right="1440" w:bottom="1440" w:left="1440" w:header="720" w:footer="720"/>')
            + '</w:sectPr>')
    document = f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<w:document {W}><w:body>{"".join(body)}{sect}</w:body></w:document>'
    styles = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<w:styles {W}>'
              '<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii="Calibri" w:hAnsi="Calibri"/><w:sz w:val="22"/></w:rPr></w:rPrDefault>'
              '<w:pPrDefault><w:pPr><w:spacing w:after="160" w:line="259" w:lineRule="auto"/></w:pPr></w:pPrDefault></w:docDefaults>'
              '<w:style w:type="paragraph" w:default="1" w:styleId="Normal"><w:name w:val="Normal"/></w:style>'
              '<w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/><w:basedOn w:val="Normal"/>'
              '<w:pPr><w:keepNext/><w:spacing w:before="240" w:after="120"/><w:outlineLvl w:val="0"/></w:pPr>'
              '<w:rPr><w:color w:val="2F5496"/><w:sz w:val="32"/></w:rPr></w:style>'
              '<w:style w:type="paragraph" w:styleId="FootnoteText"><w:name w:val="footnote text"/><w:basedOn w:val="Normal"/>'
              '<w:pPr><w:spacing w:after="0" w:line="240" w:lineRule="auto"/></w:pPr><w:rPr><w:sz w:val="18"/></w:rPr></w:style>'
              '<w:style w:type="paragraph" w:styleId="Header"><w:name w:val="header"/><w:basedOn w:val="Normal"/></w:style>'
              '<w:style w:type="paragraph" w:styleId="Footer"><w:name w:val="footer"/><w:basedOn w:val="Normal"/></w:style>'
              '<w:style w:type="table" w:styleId="TableGrid"><w:name w:val="Table Grid"/></w:style>'
              '</w:styles>')
    field = ('<w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText xml:space="preserve"> PAGE </w:instrText></w:r>'
             '<w:r><w:fldChar w:fldCharType="separate"/></w:r><w:r><w:t>1</w:t></w:r><w:r><w:fldChar w:fldCharType="end"/></w:r>')
    footer = f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<w:ftr {W}>{w_para(w_run("Page ") + field, "Footer", "<w:jc w:val=\"center\"/>")}</w:ftr>'
    header = f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<w:hdr {W}>{w_para(w_run("Sepia stress test"), "Header", "<w:jc w:val=\"right\"/>")}</w:hdr>'
    footnotes = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<w:footnotes {W}>'
                 '<w:footnote w:type="separator" w:id="-1"><w:p><w:r><w:separator/></w:r></w:p></w:footnote>'
                 '<w:footnote w:type="continuationSeparator" w:id="0"><w:p><w:r><w:continuationSeparator/></w:r></w:p></w:footnote>'
                 f'{"".join(notes)}</w:footnotes>')
    types = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
             '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
             '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
             '<Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/>'
             '<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>'
             '<Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>'
             '<Override PartName="/word/footer1.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml"/>'
             '<Override PartName="/word/header1.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml"/>'
             '<Override PartName="/word/footnotes.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.footnotes+xml"/>'
             '</Types>')
    package_rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                    '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
                    '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>'
                    '</Relationships>')
    document_rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                     f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">{"".join(rels)}</Relationships>')
    parts = {"[Content_Types].xml": types, "_rels/.rels": package_rels, "word/document.xml": document,
             "word/_rels/document.xml.rels": document_rels, "word/styles.xml": styles, "word/footer1.xml": footer,
             "word/header1.xml": header, "word/footnotes.xml": footnotes}
    with zipfile.ZipFile(path, "w") as z:
        for name, data in parts.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
        for name, data in media.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)


# ---------------------------------------------------------------------------
# PowerPoint

P = 'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" ' \
    'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" ' \
    'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"'
REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
EMU = 12700  # A point


def p_sp(sid, name, x, y, w, h, body="", geom="rect", fill=None, line=None, ph=None):
    """A shape (p:sp) at x, y (points), w by h, with paragraphs body."""
    nv = f'<p:nvPr><p:ph type="{ph}"/></p:nvPr>' if ph else "<p:nvPr/>"
    props = f'<a:xfrm><a:off x="{int(x * EMU)}" y="{int(y * EMU)}"/><a:ext cx="{int(w * EMU)}" cy="{int(h * EMU)}"/></a:xfrm>'
    props += f'<a:prstGeom prst="{geom}"><a:avLst/></a:prstGeom>'
    if fill:
        props += f'<a:solidFill><a:srgbClr val="{fill}"/></a:solidFill>'
    if line:
        props += f'<a:ln w="12700"><a:solidFill><a:srgbClr val="{line}"/></a:solidFill></a:ln>'
    text = f'<p:txBody><a:bodyPr/><a:lstStyle/>{body or "<a:p/>"}</p:txBody>' if body or ph else ""
    return (f'<p:sp><p:nvSpPr><p:cNvPr id="{sid}" name="{name}"/><p:cNvSpPr/>{nv}</p:nvSpPr>'
            f'<p:spPr>{props}</p:spPr>{text}</p:sp>')


def p_para(text, size=None, level=0, bold=False):
    props = (f' sz="{int(size * 100)}"' if size else "") + (' b="1"' if bold else "")
    lvl = f'<a:pPr lvl="{level}"/>' if level else ""
    return f'<a:p>{lvl}<a:r><a:rPr lang="en-US"{props}/><a:t>{esc(text)}</a:t></a:r></a:p>'


def p_table(sid, rng, x, y, rows, cols, size):
    cw, rh = 640 // cols, 18
    grid = "".join(f'<a:gridCol w="{cw * EMU}"/>' for _ in range(cols))
    trs = ""
    for r in range(rows):
        tcs = "".join(f'<a:tc><a:txBody><a:bodyPr/><a:lstStyle/>{p_para(number(rng) if c else sentence(rng, 2), size)}'
                      f'</a:txBody><a:tcPr/></a:tc>' for c in range(cols))
        trs += f'<a:tr h="{rh * EMU}">{tcs}</a:tr>'
    return (f'<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id="{sid}" name="Table"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>'
            f'<p:xfrm><a:off x="{int(x * EMU)}" y="{int(y * EMU)}"/><a:ext cx="{cw * cols * EMU}" cy="{rh * rows * EMU}"/></p:xfrm>'
            f'<a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/table">'
            f'<a:tbl><a:tblPr firstRow="1" bandRow="1"><a:tableStyleId>{{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}}</a:tableStyleId></a:tblPr>'
            f'<a:tblGrid>{grid}</a:tblGrid>{trs}</a:tbl></a:graphicData></a:graphic></p:graphicFrame>')


def p_picture(sid, rid, x, y, w, h):
    return (f'<p:pic><p:nvPicPr><p:cNvPr id="{sid}" name="Picture"/><p:cNvPicPr/><p:nvPr/></p:nvPicPr>'
            f'<p:blipFill><a:blip r:embed="{rid}"/><a:stretch><a:fillRect/></a:stretch></p:blipFill>'
            f'<p:spPr><a:xfrm><a:off x="{int(x * EMU)}" y="{int(y * EMU)}"/><a:ext cx="{int(w * EMU)}" cy="{int(h * EMU)}"/></a:xfrm>'
            f'<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr></p:pic>')


def make_pptx(path, slides, dense, seed):
    """Slides of a title and bullets (A), or packed with shapes, a table,
    pictures and tiny type (B, C), on one master and layout."""
    rng = random.Random(seed)
    media = {}
    for k in range(4 if dense else 2):
        data, _ = png_bytes(320, 240, seed * 10 + k, detail=dense)
        media[f"ppt/media/image{k + 1}.png"] = data
    shapes = ("rect", "roundRect", "ellipse", "triangle", "rightArrow", "star5", "hexagon", "cloud", "heart", "wedgeRectCallout")
    colours = ("4472C4", "ED7D31", "A5A5A5", "FFC000", "5B9BD5", "70AD47")
    slide_parts = {}
    for i in range(slides):
        tree = [p_sp(2, "Title", 36, 20, 648, 50, p_para(sentence(rng, 5).capitalize(), 28 if not dense else 20), ph="title")]
        rels = [f'<Relationship Id="rIdL" Type="{REL}slideLayout" Target="../slideLayouts/slideLayout1.xml"/>']
        if not dense:
            body = "".join(p_para(sentence(rng), level=rng.choice((0, 0, 1))) for _ in range(rng.randint(3, 6)))
            tree.append(p_sp(3, "Body", 36, 90, 420 if i % 5 == 0 else 648, 400, body, ph="body"))
            if i % 5 == 0:
                tree.append(p_picture(4, "rIdImg1", 470, 120, 220, 165))
                rels.append(f'<Relationship Id="rIdImg1" Type="{REL}image" Target="../media/image{1 + i % 2}.png"/>')
        else:
            sid = 3
            for k in range(40):
                x, y = rng.uniform(10, 600), rng.uniform(80, 460)
                tree.append(p_sp(sid, f"Shape {sid}", x, y, rng.uniform(30, 110), rng.uniform(20, 70),
                                 p_para(" ".join(rng.choice(WORDS) for _ in range(rng.randint(1, 6))), 7),
                                 geom=shapes[k % len(shapes)], fill=rng.choice(colours), line="1F1F1F"))
                sid += 1
            tree.append(p_sp(sid, "Notes", 20, 300, 340, 220, "".join(p_para(paragraph(rng, 3), 5) for _ in range(8))))
            sid += 1
            tree.append(p_table(sid, rng, 370, 300, 12, 5, 5))
            sid += 1
            for k in range(3):
                tree.append(p_picture(sid, f"rIdImg{k + 1}", 30 + k * 110, 470, 100, 60))
                rels.append(f'<Relationship Id="rIdImg{k + 1}" Type="{REL}image" Target="../media/image{1 + (i + k) % 4}.png"/>')
                sid += 1
        slide_parts[f"ppt/slides/slide{i + 1}.xml"] = (
            f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<p:sld {P}><p:cSld><p:spTree>'
            '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
            f'{"".join(tree)}</p:spTree></p:cSld></p:sld>')
        slide_parts[f"ppt/slides/_rels/slide{i + 1}.xml.rels"] = (
            '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
            f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">{"".join(rels)}</Relationships>')
    scheme = "".join(f'<a:{n}><a:srgbClr val="{v}"/></a:{n}>' for n, v in (
        ("dk1", "000000"), ("lt1", "FFFFFF"), ("dk2", "44546A"), ("lt2", "E7E6E6"), ("accent1", "4472C4"), ("accent2", "ED7D31"),
        ("accent3", "A5A5A5"), ("accent4", "FFC000"), ("accent5", "5B9BD5"), ("accent6", "70AD47"), ("hlink", "0563C1"), ("folHlink", "954F72")))
    theme = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<a:theme {P} name="Stress"><a:themeElements>'
             f'<a:clrScheme name="Stress">{scheme}</a:clrScheme>'
             '<a:fontScheme name="Stress"><a:majorFont><a:latin typeface="Calibri Light"/></a:majorFont><a:minorFont><a:latin typeface="Calibri"/></a:minorFont></a:fontScheme>'
             '<a:fmtScheme name="Stress"><a:fillStyleLst><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:fillStyleLst>'
             '<a:lnStyleLst><a:ln w="6350"><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:ln><a:ln w="12700"><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:ln><a:ln w="19050"><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:ln></a:lnStyleLst>'
             '<a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle></a:effectStyleLst>'
             '<a:bgFillStyleLst><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:solidFill><a:schemeClr val="phClr"/></a:solidFill><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:bgFillStyleLst></a:fmtScheme>'
             '</a:themeElements></a:theme>')
    level = lambda n, size: (f'<a:lvl{n}pPr marL="{(n - 1) * 342900 + 228600}" indent="-228600"><a:spcBef><a:spcPts val="600"/></a:spcBef>'
                             f'<a:buFont typeface="Arial"/><a:buChar char="\u2022"/><a:defRPr sz="{size}"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill>'
                             f'<a:latin typeface="+mn-lt"/></a:defRPr></a:lvl{n}pPr>')
    master = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<p:sldMaster {P}><p:cSld>'
              '<p:bg><p:bgRef idx="1001"><a:schemeClr val="bg1"/></p:bgRef></p:bg><p:spTree>'
              '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
              + p_sp(2, "Title", 36, 20, 648, 50, ph="title") + p_sp(3, "Body", 36, 90, 648, 400, ph="body")
              + p_sp(4, "Footer", 36, 505, 648, 25, p_para("Sepia stress test", 9))
              + '</p:spTree></p:cSld><p:clrMap bg1="lt1" tx1="dk1" bg2="lt2" tx2="dk2" accent1="accent1" accent2="accent2" accent3="accent3" '
              'accent4="accent4" accent5="accent5" accent6="accent6" hlink="hlink" folHlink="folHlink"/>'
              '<p:sldLayoutIdLst><p:sldLayoutId id="2147483649" r:id="rId1"/></p:sldLayoutIdLst>'
              '<p:txStyles><p:titleStyle><a:lvl1pPr><a:defRPr sz="4400"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill><a:latin typeface="+mj-lt"/></a:defRPr></a:lvl1pPr></p:titleStyle>'
              f'<p:bodyStyle>{level(1, 2400)}{level(2, 2000)}{level(3, 1800)}</p:bodyStyle><p:otherStyle/></p:txStyles></p:sldMaster>')
    layout = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<p:sldLayout {P} type="obj"><p:cSld name="Title and Content"><p:spTree>'
              '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
              '</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>')
    ids = "".join(f'<p:sldId id="{256 + i}" r:id="rIdS{i + 1}"/>' for i in range(slides))
    presentation = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<p:presentation {P}>'
                    '<p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rIdM"/></p:sldMasterIdLst>'
                    f'<p:sldIdLst>{ids}</p:sldIdLst><p:sldSz cx="9144000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/></p:presentation>')
    pres_rels = ([f'<Relationship Id="rIdM" Type="{REL}slideMaster" Target="slideMasters/slideMaster1.xml"/>',
                  f'<Relationship Id="rIdT" Type="{REL}theme" Target="theme/theme1.xml"/>']
                 + [f'<Relationship Id="rIdS{i + 1}" Type="{REL}slide" Target="slides/slide{i + 1}.xml"/>' for i in range(slides)])
    rels = lambda items: ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                          f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">{"".join(items)}</Relationships>')
    ct = "application/vnd.openxmlformats-officedocument.presentationml"
    types = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
             '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
             '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
             '<Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/>'
             f'<Override PartName="/ppt/presentation.xml" ContentType="{ct}.presentation.main+xml"/>'
             f'<Override PartName="/ppt/slideMasters/slideMaster1.xml" ContentType="{ct}.slideMaster+xml"/>'
             f'<Override PartName="/ppt/slideLayouts/slideLayout1.xml" ContentType="{ct}.slideLayout+xml"/>'
             '<Override PartName="/ppt/theme/theme1.xml" ContentType="application/vnd.openxmlformats-officedocument.theme+xml"/>'
             + "".join(f'<Override PartName="/ppt/slides/slide{i + 1}.xml" ContentType="{ct}.slide+xml"/>' for i in range(slides))
             + '</Types>')
    parts = {"[Content_Types].xml": types,
             "_rels/.rels": rels([f'<Relationship Id="rId1" Type="{REL}officeDocument" Target="ppt/presentation.xml"/>']),
             "ppt/presentation.xml": presentation, "ppt/_rels/presentation.xml.rels": rels(pres_rels),
             "ppt/slideMasters/slideMaster1.xml": master,
             "ppt/slideMasters/_rels/slideMaster1.xml.rels": rels([f'<Relationship Id="rId1" Type="{REL}slideLayout" Target="../slideLayouts/slideLayout1.xml"/>',
                                                                   f'<Relationship Id="rId2" Type="{REL}theme" Target="../theme/theme1.xml"/>']),
             "ppt/slideLayouts/slideLayout1.xml": layout,
             "ppt/slideLayouts/_rels/slideLayout1.xml.rels": rels([f'<Relationship Id="rId1" Type="{REL}slideMaster" Target="../slideMasters/slideMaster1.xml"/>']),
             "ppt/theme/theme1.xml": theme}
    parts.update(slide_parts)
    with zipfile.ZipFile(path, "w") as z:
        for name, data in parts.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
        for name, data in media.items():
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_STORED)


# ---------------------------------------------------------------------------
# Excel

S = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" ' \
    'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'


def x_column(c):
    name = ""
    while c >= 0:
        name = chr(65 + c % 26) + name
        c = c // 26 - 1
    return name


def make_xlsx(path, sheets, rows, dense, seed):
    """Sheets of a name, a date, words and numbers (A), or of forty columns
    of formatted numbers and formulas with conditional formatting, borders
    and merged cells (B, C)."""
    rng = random.Random(seed)
    texts = [sentence(rng, rng.randint(1, 4)) for _ in range(5000)] + [sentence(rng, 14) for _ in range(200)]
    columns = 40 if dense else 10
    names = [x_column(c) for c in range(columns)]
    fills = ("DDEBF7", "E2EFDA", "FFF2CC", "FCE4D6")
    styles = (f'<styleSheet {S}><numFmts count="1"><numFmt numFmtId="164" formatCode="#,##0.00;[Red]\\-#,##0.00"/></numFmts>'
              '<fonts count="2"><font><sz val="11"/><name val="Calibri"/></font><font><b/><sz val="11"/><name val="Calibri"/></font></fonts>'
              '<fills count="6"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill>'
              + "".join(f'<fill><patternFill patternType="solid"><fgColor rgb="FF{f}"/></patternFill></fill>' for f in fills) +
              '</fills><borders count="2"><border/><border><left style="thin"/><right style="thin"/><top style="thin"/><bottom style="thin"/></border></borders>'
              '<cellXfs count="8"><xf/><xf numFmtId="14"/><xf numFmtId="164"/>'
              + "".join(f'<xf numFmtId="164" fillId="{i + 2}" borderId="1"/>' for i in range(4)) +
              '<xf><alignment wrapText="1"/></xf></cellXfs><dxfs count="1"><dxf><font><color rgb="FF9C0006"/></font>'
              '<fill><patternFill><bgColor rgb="FFFFC7CE"/></patternFill></fill></dxf></dxfs></styleSheet>')
    head = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
    when = (2026, 1, 1, 0, 0, 0)
    with zipfile.ZipFile(path, "w") as z:
        def put(name, data):
            z.writestr(zipfile.ZipInfo(name, when), head + data, zipfile.ZIP_DEFLATED)

        put("[Content_Types].xml", '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Default Extension="xml" ContentType="application/xml"/>'
            '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
            '<Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/>'
            '<Override PartName="/xl/sharedStrings.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml"/>'
            + "".join(f'<Override PartName="/xl/worksheets/sheet{i + 1}.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>' for i in range(sheets)) + '</Types>')
        rels = '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        put("_rels/.rels", rels + f'<Relationship Id="rId1" Type="{REL}officeDocument" Target="xl/workbook.xml"/></Relationships>')
        put("xl/workbook.xml", f'<workbook {S}><sheets>' + "".join(f'<sheet name="Sheet{i + 1}" sheetId="{i + 1}" r:id="rId{i + 1}"/>' for i in range(sheets)) + '</sheets></workbook>')
        put("xl/_rels/workbook.xml.rels", rels + "".join(f'<Relationship Id="rId{i + 1}" Type="{REL}worksheet" Target="worksheets/sheet{i + 1}.xml"/>' for i in range(sheets)) +
            f'<Relationship Id="rIdS" Type="{REL}styles" Target="styles.xml"/><Relationship Id="rIdT" Type="{REL}sharedStrings" Target="sharedStrings.xml"/></Relationships>')
        put("xl/styles.xml", styles)
        put("xl/sharedStrings.xml", f'<sst {S}>' + "".join(f'<si><t>{esc(t)}</t></si>' for t in texts) + '</sst>')
        for sheet in range(sheets):
            parts = [f'<worksheet {S}><sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" state="frozen"/></sheetView></sheetViews><sheetData>']
            for r in range(1, rows + 1):
                cells = []
                for c in range(columns):
                    ref = f'{names[c]}{r}'
                    if dense:
                        if c == 0:
                            cells.append(f'<c r="{ref}" t="s" s="7"><v>{rng.randrange(5000, 5200)}</v></c>')
                        elif c % 10 == 9:
                            cells.append(f'<c r="{ref}" s="2"><f>SUM({names[c - 8]}{r}:{names[c - 1]}{r})</f><v>{rng.uniform(-9e3, 9e4):.4f}</v></c>')
                        else:
                            cells.append(f'<c r="{ref}" s="{3 + (r + c) % 4}"><v>{rng.uniform(-1e4, 1e4):.4f}</v></c>')
                    elif c in (0, 2):
                        cells.append(f'<c r="{ref}" t="s"><v>{rng.randrange(5000)}</v></c>')
                    elif c == 1:
                        cells.append(f'<c r="{ref}" s="1"><v>{40000 + r % 6000}</v></c>')
                    else:
                        cells.append(f'<c r="{ref}"><v>{rng.randrange(100000) / 100}</v></c>')
                parts.append(f'<row r="{r}">{"".join(cells)}</row>')
            parts.append('</sheetData>')
            if dense:
                merges = [f'AP{r}:AR{r + 2}' for r in range(2, rows - 2, 10)]
                if merges:
                    parts.append(f'<mergeCells count="{len(merges)}">' + "".join(f'<mergeCell ref="{m}"/>' for m in merges) + '</mergeCells>')
                parts.append(f'<conditionalFormatting sqref="B1:I{rows}"><cfRule type="cellIs" dxfId="0" priority="1" operator="lessThan"><formula>-5000</formula></cfRule></conditionalFormatting>'
                             f'<conditionalFormatting sqref="K1:S{rows}"><cfRule type="colorScale" priority="2"><colorScale><cfvo type="min"/><cfvo type="percentile" val="50"/><cfvo type="max"/>'
                             f'<color rgb="FFF8696B"/><color rgb="FFFFEB84"/><color rgb="FF63BE7B"/></colorScale></cfRule></conditionalFormatting>')
            parts.append('</worksheet>')
            put(f"xl/worksheets/sheet{sheet + 1}.xml", "".join(parts))


# ---------------------------------------------------------------------------
# Pictures


def scanned_page(rng, width, height, dense):
    """A page as a scanner gives it: lines of 'text' as dark strokes."""
    from PIL import Image, ImageDraw

    img = Image.new("L", (width, height), 250)
    draw = ImageDraw.Draw(img)
    margin = width // 12
    line = max(4, height // (180 if dense else 60))
    y = margin
    while y < height - margin:
        x = margin
        while x < width - margin:
            w = rng.randint(line, line * 5)
            draw.rectangle((x, y, min(x + w, width - margin), y + line * 2 // 3), fill=rng.randint(20, 70))
            x += w + line
        y += line * 3 // 2
    if dense:
        for _ in range(60):
            x0, y0 = rng.randrange(width), rng.randrange(height)
            draw.ellipse((x0, y0, x0 + rng.randint(10, width // 6), y0 + rng.randint(10, height // 6)),
                         outline=rng.randint(0, 120), width=2)
    return img


def make_tiff(path, pages, size, dense, seed):
    rng = random.Random(seed)
    width, height = size
    images = [scanned_page(rng, width, height, dense).convert("RGB" if dense else "L") for _ in range(min(pages, 8))]
    # Eight distinct pages, repeated: generating each is the slow part.
    frames = [images[i % len(images)] for i in range(pages)]
    frames[0].save(path, save_all=True, append_images=frames[1:], compression="tiff_deflate")


def make_huge_png(path, side, seed):
    _, img = png_bytes(side, side, seed, detail=True)
    img.save(path, "PNG", compress_level=6)


def make_svg(path, shapes, seed):
    rng = random.Random(seed)
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" width="4000" height="4000" viewBox="0 0 4000 4000">',
             '<rect width="4000" height="4000" fill="white"/>']
    for i in range(shapes):
        x, y = rng.uniform(0, 4000), rng.uniform(0, 4000)
        colour = "#%06x" % rng.randrange(1 << 24)
        kind = i % 4
        if kind == 0:
            parts.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{rng.uniform(2, 40):.1f}" fill="{colour}" fill-opacity="0.5"/>')
        elif kind == 1:
            parts.append(f'<rect x="{x:.1f}" y="{y:.1f}" width="{rng.uniform(4, 80):.1f}" height="{rng.uniform(4, 80):.1f}" fill="none" stroke="{colour}"/>')
        elif kind == 2:
            pts = " ".join(f"{x + rng.uniform(-60, 60):.1f},{y + rng.uniform(-60, 60):.1f}" for _ in range(8))
            parts.append(f'<polyline points="{pts}" fill="none" stroke="{colour}" stroke-width="1.5"/>')
        else:
            parts.append(f'<text x="{x:.1f}" y="{y:.1f}" font-size="{rng.uniform(6, 24):.0f}" fill="{colour}">{esc(rng.choice(WORDS))}</text>')
    parts.append("</svg>")
    with open(path, "w") as f:
        f.write("\n".join(parts))


# ---------------------------------------------------------------------------


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="stress-files", help="folder for the files (made if missing)")
    ap.add_argument("--scale", type=float, default=1.0, help="multiplies every page count")
    ap.add_argument("--only", default="pdf,epub,docx,pptx,xlsx,image", help="formats to make")
    ap.add_argument("--kinds", default="A,B,C", help="kinds to make")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    formats = set(args.only.split(","))
    kinds = set(args.kinds.upper().split(","))

    def count(n):
        return max(1, int(round(n * args.scale)))

    jobs = []
    if "pdf" in formats:
        jobs += [("A", "pdf-A-many-pages.pdf", lambda p: make_pdf(p, count(2000), False, 1)),
                 ("B", "pdf-B-few-dense-pages.pdf", lambda p: make_pdf(p, count(5), True, 2)),
                 ("C", "pdf-C-many-dense-pages.pdf", lambda p: make_pdf(p, count(1000), True, 3))]
    if "epub" in formats:
        # Chapters of about ten pages (A) or about eight packed pages (B, C).
        jobs += [("A", "epub-A-many-pages.epub", lambda p: make_epub(p, count(200), False, 4)),
                 ("B", "epub-B-few-dense-pages.epub", lambda p: make_epub(p, 1, True, 5)),
                 ("C", "epub-C-many-dense-pages.epub", lambda p: make_epub(p, count(120), True, 6))]
    if "docx" in formats:
        jobs += [("A", "docx-A-many-pages.docx", lambda p: make_docx(p, count(1500), False, 7)),
                 ("B", "docx-B-few-dense-pages.docx", lambda p: make_docx(p, count(5), True, 8)),
                 ("C", "docx-C-many-dense-pages.docx", lambda p: make_docx(p, count(600), True, 9))]
    if "pptx" in formats:
        jobs += [("A", "pptx-A-many-slides.pptx", lambda p: make_pptx(p, count(1000), False, 14)),
                 ("B", "pptx-B-few-dense-slides.pptx", lambda p: make_pptx(p, count(5), True, 15)),
                 ("C", "pptx-C-many-dense-slides.pptx", lambda p: make_pptx(p, count(500), True, 16))]
    if "xlsx" in formats:
        jobs += [("A", "xlsx-A-many-rows.xlsx", lambda p: make_xlsx(p, 1, count(100000), False, 17)),
                 ("B", "xlsx-B-few-dense-rows.xlsx", lambda p: make_xlsx(p, 1, count(300), True, 18)),
                 ("C", "xlsx-C-many-dense-sheets.xlsx", lambda p: make_xlsx(p, 10, count(10000), True, 19))]
    if "image" in formats:
        jobs += [("A", "image-A-many-pages.tiff", lambda p: make_tiff(p, count(1000), (1275, 1650), False, 10)),
                 ("B", "image-B-huge-picture.png", lambda p: make_huge_png(p, 12000, 11)),
                 ("B", "image-B-dense-drawing.svg", lambda p: make_svg(p, count(200000), 12)),
                 ("C", "image-C-many-dense-pages.tiff", lambda p: make_tiff(p, count(300), (3400, 4400), True, 13))]
    for kind, name, make in jobs:
        if kind not in kinds:
            continue
        path = os.path.join(args.out, name)
        start = time.time()
        print(f"{name:34} ...", end="", flush=True)
        make(path)
        print(f" {os.path.getsize(path) / 1e6:8.1f} MB in {time.time() - start:5.1f} s", flush=True)


if __name__ == "__main__":
    sys.exit(main())
