#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/View/SignatureDialog.h"

#include <system_error>
#include <utility>

namespace DocumentViewer {

// How wide a signature goes on the page, in points: about two inches.
static constexpr float SignatureWidth = 150.0f;

void DocumentView::OpenSignatures() {
  if (!HasTool(EditTool::Signature))
    return;
  m_SignaturesRequested = true;
}

void DocumentView::DrawSignatureDialog() {
  if (!m_SignatureDialog && !m_SignaturesRequested)
    return;
  if (!m_SignatureDialog)
    m_SignatureDialog = std::make_unique<SignatureDialog>(m_SignatureFolder);
  if (std::exchange(m_SignaturesRequested, false))
    m_SignatureDialog->Open();
  if (std::optional<std::filesystem::path> chosen = m_SignatureDialog->Draw()) {
    m_Signature = *chosen;
    SetTool(EditTool::Signature);
    m_Status = "Click on a page to sign there";
  }
}

void DocumentView::PlaceSignature(uint32_t page, ImVec2 point) {
  std::error_code ec;
  if (m_Signature.empty() || !std::filesystem::exists(m_Signature, ec)) {
    m_Signature.clear();
    OpenSignatures();
    return;
  }
  const std::filesystem::path file = m_Signature;
  m_SelectedItem = -1;
  EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
    return document.AddImage(page, point.x, point.y, file, SignatureWidth,
                             error);
  });
  // The new picture, selected, to move or resize straight away.
  if (!m_PageItems.empty() && m_EditError.empty())
    m_SelectedItem = static_cast<int>(m_PageItems.size()) - 1;
  m_Tool = EditTool::Select;
}

} // namespace DocumentViewer
