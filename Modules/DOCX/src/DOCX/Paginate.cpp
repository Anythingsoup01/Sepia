// Flowing the main story onto pages: paragraphs line by line, tables row by
// row, each page with its header and footer, its footnotes at the foot and
// the drawings anchored on it; endnotes after the last of the text.
#include "DOCX/DOCXDocument.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace DOCX {

// Room for the short line above footnotes, and between notes.
static constexpr float NoteSeparator = 14.0f;
static constexpr float NoteGap = 2.0f;

int32_t DOCXDocument::HeaderStory(uint32_t section, int kind, bool footer) const {
  // A section that doesn't have one carries on the one before's.
  for (int32_t s = static_cast<int32_t>(section); s >= 0; --s) {
    const Section &sec = m_Body.Sections[static_cast<size_t>(s)];
    const int32_t story = footer ? sec.Footer[kind] : sec.Header[kind];
    if (story >= 0)
      return story;
  }
  return -1;
}

void DOCXDocument::AddHeaders(Page &page, bool first, float &top, float &bottom,
                              Frags &footer) {
  const Section &s = m_Body.Sections[page.Section];
  const float width = std::max(s.Width - s.Left - s.Right, 24.0f);
  const int kind = first && s.TitlePage                       ? FirstHeader
                   : m_Body.EvenHeaders && page.Number % 2 == 0 ? EvenHeader
                                                               : DefaultHeader;
  top = s.Top;
  bottom = s.Height - s.Bottom;
  footer = Frags();
  auto emit = [&](Frags &to, const Frags &frags, float y) {
    Frags moved;
    moved.Add(frags, s.Left, y);
    for (const Anchored &a : moved.Floats)
      PlaceFloat(to, a.Float, page, a.ParaY, a.X);
    moved.Floats.clear();
    to.Add(moved, 0, 0);
  };
  const int32_t header = HeaderStory(page.Section, kind, false);
  if (header >= 0) {
    const Frags &frags = StoryFrags(static_cast<uint32_t>(header), width);
    emit(page.Content, frags, s.HeaderDistance);
    // A header taller than the top margin pushes the text down.
    top = std::max(top, s.HeaderDistance + frags.Height);
  }
  const int32_t footerStory = HeaderStory(page.Section, kind, true);
  if (footerStory >= 0) {
    const Frags &frags = StoryFrags(static_cast<uint32_t>(footerStory), width);
    const float y = s.Height - s.FooterDistance - frags.Height;
    emit(footer, frags, y);
    bottom = std::min(bottom, y);
  }
  bottom = std::max(bottom, top + 36);

  // The page's border.
  const BorderSet &b = s.PageBorders;
  if (b.Any()) {
    auto at = [&](const std::optional<Border> &border, float margin) {
      if (!border)
        return 0.0f;
      return s.BordersFromText ? margin - border->Space : border->Space;
    };
    const float l = at(b.Left, s.Left), r = s.Width - at(b.Right, s.Right);
    const float t = at(b.Top, s.Top), bt = s.Height - at(b.Bottom, s.Bottom);
    if (b.Top && b.Top->Shown())
      page.Content.Rules.push_back({l, t, r, t, *b.Top, Main});
    if (b.Bottom && b.Bottom->Shown())
      page.Content.Rules.push_back({l, bt, r, bt, *b.Bottom, Main});
    if (b.Left && b.Left->Shown())
      page.Content.Rules.push_back({l, t, l, bt, *b.Left, Main});
    if (b.Right && b.Right->Shown())
      page.Content.Rules.push_back({r, t, r, bt, *b.Right, Main});
  }
}

void DOCXDocument::Paginate() {
  ForgetLayouts();
  m_Pages.clear();
  m_Stories.clear();
  const std::vector<Paragraph> &paras = m_Body.Paragraphs;
  m_Laid.assign(paras.size(), Laid());
  for (size_t i = 0; i < m_Carried.size() && i < m_Laid.size(); ++i)
    m_Laid[i] = std::move(m_Carried[i]);
  m_Carried.clear();

  // What flows: the main story, then the endnotes.
  struct Item {
    Block B;
    uint32_t Section = 0;
    bool EndnotesStart = false;
  };
  std::vector<Item> flow;
  for (const Block &b : m_Body.Main)
    flow.push_back({b, b.Kind == BlockKind::Paragraph ? paras[b.Index].Section
                                                       : m_Body.Tables[b.Index].Section,
                    false});
  const uint32_t lastSection = static_cast<uint32_t>(m_Body.Sections.size() - 1);
  for (uint32_t story : m_Body.Endnotes) {
    bool first = true;
    for (const Block &b : m_Body.Stories[story].Content) {
      flow.push_back({b, lastSection, first && story == m_Body.Endnotes.front()});
      first = false;
    }
  }

  float y = 0, top = 0, bottom = 0;
  float notesHeight = 0; // Footnotes on the page, with their separator
  std::vector<uint32_t> pageNotes;
  bool bodyEmpty = true, flowedTop = false;
  float lastAfter = 0;
  std::vector<std::pair<float, float>> bands; // Drawings the text goes around
  int number = 0;
  Frags footer; // The page's, put on it last

  auto finishPage = [&]() {
    if (m_Pages.empty())
      return;
    Page &page = m_Pages.back();
    if (pageNotes.empty()) {
      page.Content.Add(footer, 0, 0);
      return;
    }
    const Section &s = m_Body.Sections[page.Section];
    const float width = s.Width - s.Left - s.Right;
    float ny = bottom - notesHeight;
    Border line;
    line.Style = BorderStyle::Single;
    line.Width = 0.5f;
    page.Content.Rules.push_back({s.Left, ny + NoteSeparator / 2, s.Left + std::min(144.0f, width),
                                  ny + NoteSeparator / 2, line, Main});
    ny += NoteSeparator;
    for (uint32_t story : pageNotes) {
      const Frags &frags = StoryFrags(story, width);
      page.Content.Add(frags, s.Left, ny);
      ny += frags.Height + NoteGap;
    }
    page.Content.Add(footer, 0, 0);
  };
  auto newPage = [&](uint32_t section) {
    finishPage();
    const bool sectionStart = m_Pages.empty() || m_Pages.back().Section != section;
    const Section &s = m_Body.Sections[section];
    if (sectionStart && s.PageStart >= 0)
      number = s.PageStart;
    else
      ++number;
    Page page;
    page.Section = section;
    page.Number = number;
    page.SectionFirst = sectionStart ? static_cast<uint32_t>(m_Pages.size())
                                     : m_Pages.back().SectionFirst;
    m_Pages.push_back(std::move(page));
    AddHeaders(m_Pages.back(), sectionStart, top, bottom, footer);
    y = top;
    bodyEmpty = true;
    notesHeight = 0;
    pageNotes.clear();
    bands.clear();
    lastAfter = 0;
  };
  auto noteHeight = [&](uint32_t story, uint32_t section) {
    const Section &s = m_Body.Sections[section];
    return StoryFrags(story, s.Width - s.Left - s.Right).Height + NoteGap;
  };
  // Footnotes of a paragraph's lines from..to.
  auto notesOf = [&](uint32_t para, size_t from, size_t to, std::vector<uint32_t> &out) {
    const Paragraph &p = paras[para];
    const Laid &laid = m_Laid[para];
    for (size_t n = 0; n < p.Notes.size() && n < laid.NoteLines.size(); ++n)
      if (!p.Notes[n].Endnote && laid.NoteLines[n] >= static_cast<int>(from) &&
          laid.NoteLines[n] < static_cast<int>(to))
        out.push_back(p.Notes[n].Story);
  };
  auto addNotes = [&](const std::vector<uint32_t> &notes, uint32_t section) {
    for (uint32_t story : notes) {
      if (std::find(pageNotes.begin(), pageNotes.end(), story) != pageNotes.end())
        continue;
      if (pageNotes.empty())
        notesHeight += NoteSeparator;
      pageNotes.push_back(story);
      notesHeight += noteHeight(story, section);
    }
  };
  // Drawings anchored in what was just put on the page, placed; those the
  // text doesn't go over leave a band it skips.
  auto placeFloats = [&]() {
    Page &page = m_Pages.back();
    std::vector<Anchored> floats = std::move(page.Content.Floats);
    page.Content.Floats.clear();
    for (const Anchored &a : floats) {
      const size_t before = page.Content.Drawings.size();
      PlaceFloat(page.Content, a.Float, page, a.ParaY, a.X);
      const Float &f = m_Body.Floats[a.Float];
      if (f.Wrapping != Wrap::None && !f.Behind && page.Content.Drawings.size() > before) {
        const DocumentCore::Rect box = page.Content.Drawings[before].Box;
        bands.push_back({box.Y0 - f.DistTop, box.Y1 + f.DistBottom});
      }
    }
  };
  auto bandAt = [&](float y0, float y1) -> const std::pair<float, float> * {
    for (const auto &band : bands)
      if (y0 < band.second - 0.01f && y1 > band.first + 0.01f)
        return &band;
    return nullptr;
  };
  auto contentWidth = [&](uint32_t section) {
    const Section &s = m_Body.Sections[section];
    return std::max(s.Width - s.Left - s.Right, 24.0f);
  };
  // The height of a paragraph's first n lines.
  auto linesHeight = [&](uint32_t para, size_t n) {
    const std::vector<Line> &lines = m_Laid[para].Lines;
    n = std::min(n, lines.size());
    return n == 0 ? 0.0f : lines[n - 1].Top + lines[n - 1].Height;
  };
  // What has to fit with the start of item i for it to start here: its
  // first lines, or all of them if they're kept together, and, while it's
  // kept with the next, the start of that one too.
  auto needed = [&](size_t i) {
    float need = 0;
    for (size_t k = i; k < flow.size() && k - i <= 8; ++k) {
      if (flow[k].B.Kind == BlockKind::Table) {
        need += 20;
        break;
      }
      const uint32_t para = flow[k].B.Index;
      const Paragraph &p = paras[para];
      const size_t n = Lay(para, contentWidth(flow[k].Section)).Lines.size();
      if (k > i)
        need += p.Before;
      const bool last = !p.KeepNext || k + 1 >= flow.size() ||
                        (flow[k + 1].B.Kind == BlockKind::Paragraph &&
                         paras[flow[k + 1].B.Index].PageBreakBefore);
      if (p.KeepLines || (!last && p.KeepNext))
        need += linesHeight(para, n);
      else
        need += linesHeight(para, p.WidowControl && n > 1 ? 2 : 1);
      if (last)
        break;
      need += p.After;
    }
    return need;
  };

  int prevPara = -1;
  for (size_t i = 0; i < flow.size(); ++i) {
    const Item &item = flow[i];
    const Section &s = m_Body.Sections[item.Section];
    const float width = contentWidth(item.Section);
    // A new section on a new page, maybe an odd or even one.
    bool fresh = false;
    if (m_Pages.empty()) {
      newPage(item.Section);
      fresh = true;
    } else if (item.Section != m_Pages.back().Section &&
               (i == 0 || flow[i - 1].Section != item.Section)) {
      if (s.Begin != Section::Start::Continuous) {
        newPage(item.Section);
        const size_t count = m_Pages.size();
        if ((s.Begin == Section::Start::OddPage && count % 2 == 0) ||
            (s.Begin == Section::Start::EvenPage && count % 2 == 1))
          newPage(item.Section);
        fresh = true;
      }
    }
    if (item.EndnotesStart) {
      Border line;
      line.Style = BorderStyle::Single;
      line.Width = 0.5f;
      m_Pages.back().Content.Rules.push_back(
          {s.Left, y + NoteSeparator / 2, s.Left + std::min(144.0f, width), y + NoteSeparator / 2,
           line, Main});
      y += NoteSeparator;
    }

    if (item.B.Kind == BlockKind::Table) {
      prevPara = -1;
      lastAfter = 0;
      LaidTable laid = LayTable(item.B.Index, width, 1);
      const struct Table &t = m_Body.Tables[item.B.Index];
      size_t headerRows = 0;
      while (headerRows < t.Rows.size() && t.Rows[headerRows].Header)
        ++headerRows;
      // The header rows again at the top of a page the table carries on to.
      auto repeatHeaders = [&](size_t r) {
        if (r < headerRows)
          return;
        for (size_t h = 0; h < headerRows; ++h) {
          AddRow(m_Pages.back().Content, item.B.Index, laid, h, s.Left, y, laid.Rows[h].Height,
                 true, true);
          y += laid.Rows[h].Height;
        }
      };
      // Footnotes in what a row puts on the page.
      auto rowNotes = [&](const Frags &added) {
        std::vector<uint32_t> notes;
        for (const Placed &p : added.Items)
          notesOf(p.Para, p.First, p.First + p.Count, notes);
        addNotes(notes, item.Section);
      };
      for (size_t r = 0; r < laid.Rows.size(); ++r) {
        int guard = 0;
        while (guard++ < 1000) {
          LaidRow &row = laid.Rows[r];
          const float avail = bottom - notesHeight - y;
          Frags added;
          if (row.Height <= avail + 0.01f) {
            AddRow(added, item.B.Index, laid, r, s.Left, y, row.Height, true, true);
            rowNotes(added);
            m_Pages.back().Content.Add(added, 0, 0);
            placeFloats();
            y += row.Height;
            bodyEmpty = false;
            break;
          }
          const bool tooTall = row.Height > bottom - top - notesHeight;
          if (!bodyEmpty && (t.Rows[r].CantSplit && !tooTall)) {
            newPage(item.Section);
            repeatHeaders(r);
            continue;
          }
          // Split the row: what fits in each cell stays here. On a page
          // with nothing else, a first line taller than it (a big picture)
          // goes on anyway, over the bottom margin: or no page would take it.
          float cut = avail;
          if (bodyEmpty) {
            float first = 1e9f;
            for (size_t c = 0; c < row.Cells.size(); ++c) {
              if (row.Cells[c].Rows < 1 || row.Cells[c].Content.Items.empty())
                continue;
              const Placed &head = row.Cells[c].Content.Items.front();
              const Line &line = m_Laid[head.Para].Lines[head.First];
              first = std::min(first, t.Rows[r].Cells[row.Cells[c].Cell].MarginTop + head.Y +
                                          line.Height);
            }
            if (first < 1e8f && first > cut)
              cut = first + 0.02f;
          }
          std::vector<Frags> rest(row.Cells.size());
          bool anything = false;
          float restHeight = 1;
          for (size_t c = 0; c < row.Cells.size(); ++c) {
            if (row.Cells[c].Rows < 1)
              continue;
            const Cell &cell = t.Rows[r].Cells[row.Cells[c].Cell];
            Frags head;
            Split(row.Cells[c].Content, cut - cell.MarginTop, head, rest[c]);
            anything = anything || !head.Items.empty();
            row.Cells[c].Content = std::move(head);
            restHeight = std::max(restHeight, rest[c].Height + cell.MarginBottom);
          }
          if (!anything && !bodyEmpty) {
            // Nothing fits: put the row back together on the next page.
            for (size_t c = 0; c < row.Cells.size(); ++c)
              if (row.Cells[c].Rows >= 1) {
                Frags whole = row.Cells[c].Content;
                whole.Add(rest[c], 0, whole.Height);
                whole.Height += rest[c].Height;
                row.Cells[c].Content = std::move(whole);
              }
            newPage(item.Section);
            repeatHeaders(r);
            continue;
          }
          AddRow(added, item.B.Index, laid, r, s.Left, y, std::max(cut, 1.0f), true, false);
          rowNotes(added);
          m_Pages.back().Content.Add(added, 0, 0);
          placeFloats();
          for (size_t c = 0; c < row.Cells.size(); ++c)
            if (row.Cells[c].Rows >= 1)
              row.Cells[c].Content = std::move(rest[c]);
          row.Height = restHeight;
          newPage(item.Section);
          repeatHeaders(r);
        }
      }
      continue;
    }

    // A paragraph.
    const uint32_t para = item.B.Index;
    const Paragraph &p = paras[para];
    const Laid &laid = Lay(para, width);
    if (!fresh && p.PageBreakBefore && !bodyEmpty) {
      newPage(item.Section);
      fresh = true;
    }
    if (fresh)
      flowedTop = false;

    // Space before; none at the top of a page the text flowed onto, and
    // none between paragraphs of a style that says so.
    float before = p.Continued ? 0 : p.Before;
    if (prevPara >= 0 && paras[static_cast<size_t>(prevPara)].Style == p.Style && !p.Continued) {
      if (p.Contextual)
        before = 0;
      if (paras[static_cast<size_t>(prevPara)].Contextual && !bodyEmpty) {
        y -= lastAfter;
        lastAfter = 0;
      }
    }
    if (bodyEmpty && flowedTop)
      before = 0;
    const bool groupTop = prevPara < 0 || !SameBorders(static_cast<uint32_t>(prevPara), para);
    const int nextPara = i + 1 < flow.size() && flow[i + 1].B.Kind == BlockKind::Paragraph
                             ? static_cast<int>(flow[i + 1].B.Index)
                             : -1;
    const bool groupBottom = nextPara < 0 || !SameBorders(para, static_cast<uint32_t>(nextPara));
    if (groupTop)
      before += BorderSpace(para, true);

    // Moved to a new page when what has to start together doesn't fit, as
    // long as it would fit on an empty one.
    const float need = needed(i);
    if (!bodyEmpty && y + before + need > bottom - notesHeight && need <= bottom - top) {
      newPage(item.Section);
      flowedTop = true;
      before = groupTop ? BorderSpace(para, true) : 0;
    }
    y += before;

    // Its drawings: placed from where it starts.
    for (uint32_t f : p.Floats)
      m_Pages.back().Content.Floats.push_back({f, y, s.Left});
    placeFloats();

    const size_t n = laid.Lines.size();
    size_t k = 0;
    while (k < n) {
      // Past drawings the text goes around.
      while (const auto *band = bandAt(y, y + laid.Lines[k].Height))
        y = band->second;
      // As many lines as fit, with their footnotes; at least one on an
      // empty page.
      size_t c = 0;
      float yy = y, notesAdd = 0;
      bool byBand = false;
      std::vector<uint32_t> pending;
      while (k + c < n) {
        const Line &l = laid.Lines[k + c];
        if (bandAt(yy, yy + l.Height)) {
          byBand = true;
          break;
        }
        std::vector<uint32_t> lineNotes;
        notesOf(para, k + c, k + c + 1, lineNotes);
        float add = 0;
        for (uint32_t story : lineNotes)
          if (std::find(pageNotes.begin(), pageNotes.end(), story) == pageNotes.end() &&
              std::find(pending.begin(), pending.end(), story) == pending.end())
            add += noteHeight(story, item.Section) +
                   (pageNotes.empty() && pending.empty() ? NoteSeparator : 0);
        if (yy + l.Height > bottom - notesHeight - notesAdd - add + 0.01f)
          break;
        yy += l.Height;
        notesAdd += add;
        pending.insert(pending.end(), lineNotes.begin(), lineNotes.end());
        ++c;
      }
      if (c == 0 && bodyEmpty && !byBand)
        c = 1;
      if (!byBand && k + c < n && p.WidowControl && n > 1) {
        // Not one line alone at the bottom of a page...
        if (k == 0 && c == 1 && !bodyEmpty)
          c = 0;
        // ...nor alone at the top of the next: one more goes with it, or,
        // if that would leave the first line alone, the whole paragraph.
        else if (n - (k + c) == 1 && c >= 2 && --c == 1 && k == 0 && !bodyEmpty)
          c = 0;
      }
      if (c > 0) {
        std::vector<uint32_t> notes;
        notesOf(para, k, k + c, notes);
        addNotes(notes, item.Section);
        AddParagraph(m_Pages.back().Content, para, static_cast<uint32_t>(k),
                     static_cast<uint32_t>(c), s.Left, y, groupTop && k == 0,
                     groupBottom && k + c == n);
        y += laid.Lines[k + c - 1].Top + laid.Lines[k + c - 1].Height - laid.Lines[k].Top;
        k += c;
        bodyEmpty = false;
      }
      if (k < n) {
        if (byBand) {
          if (const auto *band = bandAt(y, y + laid.Lines[k].Height)) {
            y = band->second;
            if (y + laid.Lines[k].Height <= bottom - notesHeight)
              continue;
          }
        }
        // The page's section, for a continuous section that started on it.
        newPage(m_Pages.back().Section);
        flowedTop = true;
      }
    }
    if (groupBottom)
      y += BorderSpace(para, false);
    y += p.After;
    lastAfter = p.After;
    prevPara = static_cast<int>(para);
  }
  if (m_Pages.empty())
    newPage(0);
  finishPage();
  m_TotalPages = static_cast<int>(m_Pages.size());

  // Where every paragraph ended up.
  m_Places.assign(paras.size(), {});
  for (uint32_t pi = 0; pi < m_Pages.size(); ++pi)
    for (uint32_t ii = 0; ii < m_Pages[pi].Content.Items.size(); ++ii)
      m_Places[m_Pages[pi].Content.Items[ii].Para].push_back({pi, ii});
}

} // namespace DOCX
