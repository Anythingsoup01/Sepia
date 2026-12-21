#include "PDF/PDFLinks.h"
#include "PDF/PDFGeometry.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFOutlineDocumentHelper.hh>
#include <qpdf/QPDFOutlineObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>

#include <algorithm>
#include <map>
#include <set>

namespace PDF::Links {

namespace {

// What's needed to turn destinations into pages and heights.
struct Pages {
  std::vector<QPDFPageObjectHelper> List;
  std::map<QPDFObjGen, int32_t> Index;

  explicit Pages(QPDF &pdf) : List(QPDFPageDocumentHelper(pdf).getAllPages()) {
    for (size_t i = 0; i < List.size(); ++i)
      Index[List[i].getObjectHandle().getObjGen()] = static_cast<int32_t>(i);
  }
};

double Number(QPDFObjectHandle h, double fallback) {
  return h.isNumber() ? h.getNumericValue() : fallback;
}

// An explicit destination, [page /XYZ left top zoom] and the like, as a page
// and the height of its top. Names are resolved first.
DocumentCore::Destination Resolve(QPDFObjectHandle dest, Pages &pages,
                                  QPDFOutlineDocumentHelper &outlines) {
  DocumentCore::Destination out;
  if (dest.isName() || dest.isString())
    dest = outlines.resolveNamedDest(dest);
  if (dest.isDictionary()) // A named destination's value may be << /D [...] >>
    dest = dest.getKey("/D");
  if (!dest.isArray() || dest.getArrayNItems() < 1)
    return out;

  QPDFObjectHandle page = dest.getArrayItem(0);
  if (page.isIndirect()) {
    auto it = pages.Index.find(page.getObjGen());
    if (it == pages.Index.end())
      return out;
    out.Page = it->second;
  } else if (page.isInteger()) { // Some writers give the index
    long long index = page.getIntValue();
    if (index < 0 || index >= static_cast<long long>(pages.List.size()))
      return out;
    out.Page = static_cast<int32_t>(index);
  } else {
    return out;
  }

  // How far down: the given top, where the kind of destination has one.
  int topAt = -1, leftAt = -1;
  std::string kind =
      dest.getArrayNItems() > 1 && dest.getArrayItem(1).isName()
          ? dest.getArrayItem(1).getName()
          : "";
  if (kind == "/XYZ")
    leftAt = 2, topAt = 3;
  else if (kind == "/FitH" || kind == "/FitBH")
    topAt = 2;
  else if (kind == "/FitR")
    leftAt = 2, topAt = 5;
  if (topAt < 0 || dest.getArrayNItems() <= topAt ||
      !dest.getArrayItem(topAt).isNumber())
    return out;

  Geometry g = GetGeometry(pages.List[out.Page]);
  double left =
      leftAt >= 0 && dest.getArrayNItems() > leftAt
          ? Number(dest.getArrayItem(leftAt), g.X0)
          : g.X0;
  double top = dest.getArrayItem(topAt).getNumericValue();
  float y = ToView(g, left, top).second;
  float height = static_cast<float>(g.Rotate % 180 ? g.Width() : g.Height());
  out.Y = std::clamp(y, 0.0f, height);
  return out;
}

// A link's or outline entry's /Dest, or its /A action if it goes somewhere
// in the document or to a web address.
void ReadTarget(QPDFObjectHandle dict, Pages &pages,
                QPDFOutlineDocumentHelper &outlines,
                DocumentCore::Destination &target, std::string &uri) {
  if (dict.hasKey("/Dest")) {
    target = Resolve(dict.getKey("/Dest"), pages, outlines);
    return;
  }
  QPDFObjectHandle action = dict.getKey("/A");
  if (!action.isDictionary())
    return;
  QPDFObjectHandle kind = action.getKey("/S");
  if (!kind.isName())
    return;
  if (kind.getName() == "/GoTo") {
    target = Resolve(action.getKey("/D"), pages, outlines);
  } else if (kind.getName() == "/URI") {
    QPDFObjectHandle address = action.getKey("/URI");
    if (address.isString())
      uri = address.getUTF8Value();
  } else if (kind.getName() == "/Named") {
    // The few standard named actions that move around the document.
    QPDFObjectHandle name = action.getKey("/N");
    int32_t last = static_cast<int32_t>(pages.List.size()) - 1;
    if (name.isName() && name.getName() == "/FirstPage")
      target.Page = 0;
    else if (name.isName() && name.getName() == "/LastPage")
      target.Page = last;
  }
}

void ReadItems(std::vector<QPDFOutlineObjectHelper> items, Pages &pages,
               QPDFOutlineDocumentHelper &outlines,
               std::vector<DocumentCore::OutlineItem> &out,
               std::set<QPDFObjGen> &seen, int depth) {
  // Damaged files can have loops, or nest absurdly deep.
  if (depth > 32)
    return;
  for (QPDFOutlineObjectHelper &item : items) {
    QPDFObjectHandle handle = item.getObjectHandle();
    if (handle.isIndirect() && !seen.insert(handle.getObjGen()).second)
      continue;
    DocumentCore::OutlineItem entry;
    entry.Title = item.getTitle();
    // Titles sometimes carry line breaks or tabs; they're shown on one line.
    for (char &c : entry.Title)
      if (c == '\n' || c == '\r' || c == '\t')
        c = ' ';
    std::string uri; // Outline entries to web addresses aren't followed
    ReadTarget(handle, pages, outlines, entry.Target, uri);
    entry.Open = item.getCount() > 0;
    ReadItems(item.getKids(), pages, outlines, entry.Children, seen,
              depth + 1);
    out.push_back(std::move(entry));
  }
}

} // namespace

void ReadLinks(QPDF &pdf, std::vector<DocumentCore::PageLink> &out) {
  out.clear();
  Pages pages(pdf);
  QPDFOutlineDocumentHelper outlines(pdf);
  for (size_t i = 0; i < pages.List.size(); ++i) {
    QPDFObjectHandle annots = pages.List[i].getObjectHandle().getKey("/Annots");
    if (!annots.isArray())
      continue;
    Geometry g = GetGeometry(pages.List[i]);
    for (QPDFObjectHandle annot : annots.aitems()) {
      if (!annot.isDictionary() || !annot.getKey("/Subtype").isName() ||
          annot.getKey("/Subtype").getName() != "/Link" ||
          !annot.getKey("/Rect").isRectangle())
        continue;
      DocumentCore::PageLink link;
      link.Page = static_cast<uint32_t>(i);
      link.Area = ToView(g, annot.getKey("/Rect").getArrayAsRectangle());
      ReadTarget(annot, pages, outlines, link.Target, link.Uri);
      if (link.Target.Page < 0 && link.Uri.empty())
        continue;
      if (link.Area.X1 - link.Area.X0 < 1.0f ||
          link.Area.Y1 - link.Area.Y0 < 1.0f)
        continue;
      out.push_back(std::move(link));
    }
  }
}

void ReadOutline(QPDF &pdf, std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  QPDFOutlineDocumentHelper outlines(pdf);
  if (!outlines.hasOutlines())
    return;
  Pages pages(pdf);
  std::set<QPDFObjGen> seen;
  ReadItems(outlines.getTopLevelOutlines(), pages, outlines, out, seen, 0);
}

} // namespace PDF::Links
