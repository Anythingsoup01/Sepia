#include "PDFEdit/PDFTemplates.h"
#include "PDFEdit/PDFPageItems.h"

#include "DocumentCore/Fonts.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace PDFEdit::Templates {

using DocumentCore::PageItem;
using DocumentCore::PageSize;
using DocumentCore::Rect;
using DocumentCore::TextAlign;

std::vector<DocumentCore::DocumentTemplate> List() {
  return {
      {"resume", "Resume",
       "One page: profile, experience, education and skills"},
      {"letter", "Letter", "A business letter, with your address and theirs"},
      {"flyer", "Flyer", "A bold poster for an event: what, when and where"},
      {"invoice", "Invoice", "Bill a client: items, quantities and a total"},
      {"meeting-notes", "Meeting Notes",
       "Attendees, agenda, notes, decisions and action items"},
      {"certificate", "Certificate",
       "An award, sideways on the page, with a frame and signatures"},
  };
}

QPDFObjectHandle AddPage(QPDF &pdf, PageSize size) {
  QPDFObjectHandle page = QPDFObjectHandle::newDictionary();
  page.replaceKey("/Type", QPDFObjectHandle::newName("/Page"));
  page.replaceKey("/MediaBox",
                  QPDFObjectHandle::newArray(QPDFObjectHandle::Rectangle(
                      0.0, 0.0, size.Width, size.Height)));
  page.replaceKey("/Resources", QPDFObjectHandle::newDictionary());
  page.replaceKey("/Contents", QPDFObjectHandle::newStream(&pdf, ""));
  page = pdf.makeIndirectObject(page);
  QPDFPageDocumentHelper(pdf).addPage(QPDFPageObjectHelper(page), false);
  return page;
}

namespace {

// How a line or paragraph of a template looks.
struct Look {
  float Size = 10.5f;
  uint32_t Color = 0x1F2937;
  bool Bold = false;
  bool Italic = false;
  bool Serif = false;
  TextAlign Align = TextAlign::Left;
};

// One page being laid out, top to bottom, in points from its top left.
class Page {
public:
  Page(QPDF &pdf, PageSize size) : m_Pdf(pdf), W(size.Width), H(size.Height) {
    AddPage(pdf, size);
    m_Index = static_cast<uint32_t>(pdf.getAllPages().size() - 1);
    m_Sans = DocumentCore::Fonts::DefaultFamily();
    DocumentCore::Fonts::FontFile file;
    m_Serif = DocumentCore::Fonts::Find("serif", false, false, file)
                  ? file.Family
                  : m_Sans;
  }

  void Block(float x0, float y0, float x1, float y1, uint32_t rgb) {
    PageItems::AddColorBlock(m_Pdf, m_Index, Rect{x0, y0, x1, y1}, rgb);
  }

  // Text whose first line's left edge (for left aligned text) is at x, its
  // top at y, wrapped to width. Returns where the box ends, below its last
  // line.
  float Text(float x, float y, float width, const std::string &text,
             const Look &look) {
    const float pad = static_cast<float>(PageItems::TextPadding);
    PageItem item;
    item.Type = DocumentCore::PageItemType::Text;
    item.Page = m_Index;
    item.Text = text;
    item.Style.Font = look.Serif ? m_Serif : m_Sans;
    item.Style.Size = look.Size;
    item.Style.Color = look.Color;
    item.Style.Bold = look.Bold;
    item.Style.Italic = look.Italic;
    item.Style.Align = look.Align;
    item.Box = Rect{x - pad, y - pad, x + width + pad, y - pad + 1.0f};
    PageItems::AddText(m_Pdf, item);
    // It grew to fit its text, and went last on its page.
    std::vector<PageItem> items;
    PageItems::List(m_Pdf, items);
    float bottom = y + look.Size * 1.3f;
    for (const PageItem &i : items)
      if (i.Page == m_Index)
        bottom = i.Box.Y1 - pad;
    return bottom;
  }

  // Text across the page between the margins.
  float Line(float y, const std::string &text, const Look &look) {
    return Text(Margin, y, W - Margin * 2.0f, text, look);
  }

  // A thin rule across the page between the margins.
  void Rule(float y, uint32_t rgb, float thickness = 0.75f) {
    Block(Margin, y, W - Margin, y + thickness, rgb);
  }

  QPDF &m_Pdf;
  const float W, H;
  float Margin = 54.0f;

private:
  uint32_t m_Index = 0;
  std::string m_Sans, m_Serif;
};

// Colours the templates share.
constexpr uint32_t Ink = 0x1F2937;
constexpr uint32_t Grey = 0x6B7280;
constexpr uint32_t Light = 0xE5E7EB;
constexpr uint32_t Blue = 0x2563EB;

Look Size(float size, uint32_t color = Ink, bool bold = false) {
  Look look;
  look.Size = size;
  look.Color = color;
  look.Bold = bold;
  return look;
}

Look Aligned(Look look, TextAlign align) {
  look.Align = align;
  return look;
}

void Resume(QPDF &pdf, PageSize paper) {
  Page p(pdf, paper);
  const float right = p.W - p.Margin;
  const float width = p.W - p.Margin * 2.0f;
  float y = p.Margin;
  y = p.Line(y, "Your Name", Size(28.0f, Ink, true));
  y = p.Line(y + 2.0f, "Job Title", Size(13.0f, Blue));
  y = p.Line(y + 4.0f,
             "email@example.com  \u00B7  (555) 123-4567  \u00B7  City, "
             "State  \u00B7  linkedin.com/in/yourname",
             Size(9.5f, Grey));
  y += 10.0f;
  p.Block(p.Margin, y, right, y + 2.0f, Blue);
  y += 16.0f;

  auto section = [&](const char *title) {
    y = p.Line(y, title, Size(10.5f, Blue, true));
    y += 4.0f;
  };
  // A role or a course: what and where on the left, when on the right.
  auto entry = [&](const char *what, const char *when, const char *where) {
    p.Text(p.Margin, y + 1.0f, width, when,
           Aligned(Size(9.5f, Grey), TextAlign::Right));
    p.Text(p.Margin, y, width * 0.7f, what, Size(11.0f, Ink, true));
    y = p.Line(y + 15.0f, where, Size(9.5f, Grey));
  };

  section("PROFILE");
  y = p.Line(y,
             "Two or three sentences about who you are, what you do best "
             "and the kind of role you're looking for. Click any text on "
             "this page to replace it with your own.",
             Size(10.5f));
  y += 16.0f;

  section("EXPERIENCE");
  entry("Job Title, Company Name", "2021 \u2013 Present", "City, State");
  y = p.Line(y + 4.0f,
             "\u2022  An achievement, with a number that shows its effect\n"
             "\u2022  A responsibility you held, and what came of it\n"
             "\u2022  A project you led or a skill you used",
             Size(10.5f));
  y += 12.0f;
  entry("Job Title, Company Name", "2017 \u2013 2021", "City, State");
  y = p.Line(y + 4.0f,
             "\u2022  An achievement, with a number that shows its effect\n"
             "\u2022  A responsibility you held, and what came of it",
             Size(10.5f));
  y += 16.0f;

  section("EDUCATION");
  entry("Degree, Field of Study", "2013 \u2013 2017", "University Name");
  y += 16.0f;

  section("SKILLS");
  y = p.Line(y,
             "Skill  \u00B7  Skill  \u00B7  Skill  \u00B7  Skill  \u00B7  "
             "Skill  \u00B7  Language (fluent)",
             Size(10.5f));
}

void Letter(QPDF &pdf, PageSize paper) {
  Page p(pdf, paper);
  p.Margin = 72.0f;
  float y = p.Margin;
  y = p.Line(y, "Your Name", Size(20.0f, Ink, true));
  y = p.Line(y + 4.0f,
             "123 Street Address  \u00B7  City, State ZIP  \u00B7  "
             "email@example.com  \u00B7  (555) 123-4567",
             Size(9.5f, Grey));
  y += 12.0f;
  p.Rule(y, Light);
  y += 28.0f;

  Look body = Size(11.0f);
  body.Serif = true;
  y = p.Line(y, "Month Day, Year", body);
  y += 20.0f;
  y = p.Line(y,
             "Recipient Name\nTitle\nCompany Name\n123 Street Address\n"
             "City, State ZIP",
             body);
  y += 20.0f;
  y = p.Line(y, "Dear Recipient Name,", body);
  y += 12.0f;
  const char *paragraphs[] = {
      "Start with why you're writing, in a sentence or two: what you're "
      "asking for, offering or replying to.",
      "Use the middle of the letter for the details: what the reader needs "
      "to know, in the order they'll need it. Keep each paragraph to one "
      "idea, so the letter is easy to follow.",
      "Close by saying what happens next, or what you'd like the reader to "
      "do, and thank them for their time.",
  };
  for (const char *paragraph : paragraphs)
    y = p.Line(y, paragraph, body) + 10.0f;
  y += 8.0f;
  y = p.Line(y, "Sincerely,", body);
  y += 40.0f;
  p.Line(y, "Your Name", body);
}

void Flyer(QPDF &pdf, PageSize paper) {
  Page p(pdf, paper);
  constexpr uint32_t Navy = 0x1E3A8A, Amber = 0xF59E0B;
  const float band = std::round(p.H * 0.44f);
  const float inset = p.Margin;
  const float width = p.W - inset * 2.0f;
  p.Block(0.0f, 0.0f, p.W, band, Navy);
  p.Block(0.0f, band, p.W, band + 8.0f, Amber);

  float y = std::round(p.H * 0.12f);
  y = p.Line(y, "YOU'RE INVITED",
             Aligned(Size(13.0f, Amber, true), TextAlign::Center));
  y = p.Line(y + 10.0f, "Event Title",
             Aligned(Size(58.0f, 0xFFFFFF, true), TextAlign::Center));
  p.Text(inset + width * 0.1f, y + 10.0f, width * 0.8f,
         "A short line about what makes it worth coming to",
         Aligned(Size(17.0f, 0xDBEAFE), TextAlign::Center));

  y = band + 64.0f;
  y = p.Line(y, "SATURDAY, JUNE 14",
             Aligned(Size(24.0f, Navy, true), TextAlign::Center));
  y = p.Line(y + 6.0f, "7:00 PM \u2013 10:00 PM",
             Aligned(Size(17.0f, Ink), TextAlign::Center));
  y = p.Line(y + 6.0f, "Venue Name  \u00B7  123 Main Street, City",
             Aligned(Size(14.0f, Grey), TextAlign::Center));
  y += 30.0f;
  p.Text(inset + width * 0.08f, y, width * 0.84f,
         "Say what will happen, who it's for and anything people should "
         "bring or know before they come. Two or three sentences are plenty: "
         "the title and the date do most of the work.",
         Aligned(Size(13.0f, Ink), TextAlign::Center));

  const float foot = p.H - 64.0f;
  p.Block(0.0f, foot, p.W, p.H, Navy);
  p.Line(foot + 22.0f,
         "More information: website.com  \u00B7  (555) 123-4567",
         Aligned(Size(12.0f, 0xFFFFFF), TextAlign::Center));
}

void Invoice(QPDF &pdf, PageSize paper) {
  Page p(pdf, paper);
  const float left = p.Margin, right = p.W - p.Margin;
  const float width = right - left;
  float y = p.Margin;
  const float heading = p.Text(left + width * 0.5f, y, width * 0.5f,
                              "INVOICE",
                              Aligned(Size(28.0f, Blue, true), TextAlign::Right));
  float details = p.Text(left + width * 0.5f, heading + 4.0f, width * 0.5f,
                         "Invoice no. 0001\nDate: Month Day, Year\n"
                         "Due: Month Day, Year",
                         Aligned(Size(10.0f, Ink), TextAlign::Right));
  y = p.Text(left, y + 4.0f, width * 0.5f, "Your Company",
             Size(20.0f, Ink, true));
  float info = p.Text(left, y + 4.0f, width * 0.5f,
                      "123 Street Address\nCity, State ZIP\n"
                      "email@example.com  \u00B7  (555) 123-4567",
                      Size(9.5f, Grey));
  y = std::max(info, details) + 28.0f;

  y = p.Line(y, "BILL TO", Size(9.0f, Grey, true));
  y = p.Line(y + 4.0f,
             "Client Name\nCompany Name\n123 Street Address\nCity, State ZIP",
             Size(10.5f));
  y += 28.0f;

  // The table: description, then three columns of numbers on the right.
  const float qty = right - width * 0.40f, price = right - width * 0.22f;
  const float columnWidth = width * 0.16f;
  auto row = [&](float top, const char *what, const char *q, const char *each,
                 const char *amount, const Look &look) {
    p.Text(left + 8.0f, top, qty - left - 16.0f - columnWidth, what, look);
    p.Text(qty - columnWidth, top, columnWidth, q,
           Aligned(look, TextAlign::Right));
    p.Text(price - columnWidth, top, columnWidth, each,
           Aligned(look, TextAlign::Right));
    p.Text(right - 8.0f - columnWidth, top, columnWidth, amount,
           Aligned(look, TextAlign::Right));
  };
  p.Block(left, y, right, y + 24.0f, 0xEFF6FF);
  row(y + 6.0f, "Description", "Qty", "Unit price", "Amount",
      Size(9.5f, Blue, true));
  y += 24.0f;
  const char *items[][4] = {
      {"Service or product", "1", "$0.00", "$0.00"},
      {"Service or product", "1", "$0.00", "$0.00"},
      {"Service or product", "1", "$0.00", "$0.00"},
      {"Service or product", "1", "$0.00", "$0.00"},
  };
  for (const auto &item : items) {
    row(y + 8.0f, item[0], item[1], item[2], item[3], Size(10.5f));
    y += 28.0f;
    p.Block(left, y, right, y + 0.5f, Light);
  }
  y += 14.0f;

  const float labels = right - width * 0.40f;
  auto total = [&](const char *label, const char *amount, const Look &look) {
    p.Text(labels, y, width * 0.22f, label, look);
    p.Text(right - 8.0f - columnWidth, y, columnWidth, amount,
           Aligned(look, TextAlign::Right));
    y += look.Size + 10.0f;
  };
  total("Subtotal", "$0.00", Size(10.5f));
  total("Tax (0%)", "$0.00", Size(10.5f));
  p.Block(labels, y - 3.0f, right, y - 2.0f, Ink);
  y += 4.0f;
  total("Total due", "$0.00", Size(13.0f, Blue, true));

  y += 36.0f;
  y = p.Line(y, "Thank you for your business!", Size(11.0f, Ink, true));
  p.Line(y + 4.0f,
         "Payment is due within 30 days. Bank transfer to: Account Name, "
         "account number 00000000, sort code 00-00-00.",
         Size(9.5f, Grey));
}

void MeetingNotes(QPDF &pdf, PageSize paper) {
  Page p(pdf, paper);
  constexpr uint32_t Teal = 0x0F766E;
  float y = p.Margin;
  y = p.Line(y, "Meeting Title", Size(24.0f, Ink, true));
  y = p.Line(y + 4.0f, "Month Day, Year  \u00B7  10:00 \u2013 11:00  \u00B7  "
                       "Room or call link",
             Size(10.5f, Grey));
  y += 12.0f;
  p.Block(p.Margin, y, p.W - p.Margin, y + 2.0f, Teal);
  y += 18.0f;

  // room: space left under the text, to write in.
  auto section = [&](const char *title, const char *text, float room = 0.0f) {
    y = p.Line(y, title, Size(12.0f, Teal, true));
    y = p.Line(y + 4.0f, text, Size(10.5f));
    y += 20.0f + room;
  };
  section("Attendees", "Name, Name, Name, Name");
  section("Agenda", "1.  First topic\n2.  Second topic\n3.  Third topic");
  section("Notes",
          "What was discussed, under each topic. Write down the reasons "
          "behind decisions too: they're what people forget first.",
          90.0f);
  section("Decisions", "\u2022  A decision that was made\n"
                       "\u2022  Another decision",
          20.0f);
  section("Action items",
          "\u2022  Task  \u2014  Owner  \u2014  Due date\n"
          "\u2022  Task  \u2014  Owner  \u2014  Due date\n"
          "\u2022  Task  \u2014  Owner  \u2014  Due date");
  section("Next meeting", "Month Day, Year, 10:00");
}

void Certificate(QPDF &pdf, PageSize paper) {
  // Sideways: the long side across.
  PageSize landscape{std::max(paper.Width, paper.Height),
                     std::min(paper.Width, paper.Height)};
  Page p(pdf, landscape);
  constexpr uint32_t Gold = 0xB45309, Brown = 0x78350F;
  // Two frames, thick outside and thin inside, each from four bars.
  auto frame = [&](float inset, float thickness) {
    const float x0 = inset, y0 = inset, x1 = p.W - inset, y1 = p.H - inset;
    p.Block(x0, y0, x1, y0 + thickness, Gold);
    p.Block(x0, y1 - thickness, x1, y1, Gold);
    p.Block(x0, y0, x0 + thickness, y1, Gold);
    p.Block(x1 - thickness, y0, x1, y1, Gold);
  };
  frame(28.0f, 6.0f);
  frame(42.0f, 1.0f);

  Look title = Aligned(Size(44.0f, Brown, true), TextAlign::Center);
  title.Serif = true;
  Look name = Aligned(Size(38.0f, Ink), TextAlign::Center);
  name.Serif = true;
  name.Italic = true;
  Look plain = Aligned(Size(13.0f, Grey), TextAlign::Center);

  p.Margin = 90.0f;
  float y = std::round(p.H * 0.16f);
  y = p.Line(y, "CERTIFICATE", title);
  y = p.Line(y + 2.0f, "OF ACHIEVEMENT",
             Aligned(Size(15.0f, Gold, true), TextAlign::Center));
  y = p.Line(y + 30.0f, "This certificate is presented to", plain);
  y = p.Line(y + 14.0f, "Recipient Name", name);
  p.Block(p.W * 0.28f, y + 6.0f, p.W * 0.72f, y + 7.0f, Gold);
  p.Text(p.W * 0.2f, y + 22.0f, p.W * 0.6f,
         "for outstanding work on a project or in a role, in a line or two "
         "that say what they did and why it mattered.",
         plain);

  // Signatures: a line each, with who signed under it.
  const float lineY = p.H - 118.0f, half = p.W * 0.5f;
  const float lineWidth = p.W * 0.26f;
  for (float centre : {half - p.W * 0.22f, half + p.W * 0.22f}) {
    p.Block(centre - lineWidth * 0.5f, lineY, centre + lineWidth * 0.5f,
            lineY + 0.75f, Ink);
  }
  p.Text(half - p.W * 0.22f - lineWidth * 0.5f, lineY + 8.0f, lineWidth,
         "Name, Title", Aligned(Size(11.0f), TextAlign::Center));
  p.Text(half + p.W * 0.22f - lineWidth * 0.5f, lineY + 8.0f, lineWidth,
         "Month Day, Year", Aligned(Size(11.0f), TextAlign::Center));
}

} // namespace

void Build(QPDF &pdf, const std::string &id, PageSize paper) {
  if (paper.Width < 72.0f || paper.Height < 72.0f)
    paper = PageSize{612.0f, 792.0f};
  if (id == "resume")
    Resume(pdf, paper);
  else if (id == "letter")
    Letter(pdf, paper);
  else if (id == "flyer")
    Flyer(pdf, paper);
  else if (id == "invoice")
    Invoice(pdf, paper);
  else if (id == "meeting-notes")
    MeetingNotes(pdf, paper);
  else if (id == "certificate")
    Certificate(pdf, paper);
  else
    AddPage(pdf, paper);
}

} // namespace PDFEdit::Templates
