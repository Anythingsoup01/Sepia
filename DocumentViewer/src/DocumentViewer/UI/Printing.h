#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// Printing through the desktop's print dialog (GTK's, as the file dialogs
// use). The PDF itself goes to the printer, so it prints at full quality;
// the printing system turns it into what the printer needs, and handles
// copies and page ranges.
namespace DocumentViewer::Printing {

enum class Result { Cancelled, Sent, Failed };

// Shows the print dialog for file, a PDF, and sends it to the printer chosen.
// currentPage (0 based) is offered as "Current page". On Failed, error says
// why. Sending finishes in the background: call Poll every frame.
Result Print(const std::filesystem::path &file, const std::string &title,
             uint32_t currentPage, std::string &error);

// Lets a job being sent move along. Returns true, with message set, once
// it's done: sent, or why it failed (failed true).
bool Poll(std::string &message, bool &failed);
// A print job is still being sent (Poll has work to do every frame).
bool IsSending();

} // namespace DocumentViewer::Printing
