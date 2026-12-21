#include "DocumentViewer/UI/Printing.h"

#include <dlfcn.h>

namespace DocumentViewer::Printing {

// GTK 3 is already in the process (the file dialogs link it), but its
// headers would need pkg-config in the build. The few functions used here
// are looked up instead; GTK 3's interface no longer changes.
namespace {

using gboolean = int;
struct GError {
  uint32_t Domain;
  int Code;
  char *Message;
};
using JobDone = void (*)(void *job, void *data, const GError *error);

struct Gtk {
  gboolean (*InitCheck)(int *, char ***);
  void *(*DialogNew)(const char *title, void *parent);
  void (*SetCapabilities)(void *dialog, int capabilities);
  void (*SetCurrentPage)(void *dialog, int page);
  void (*SetSettings)(void *dialog, void *settings);
  void *(*GetSettings)(void *dialog);
  void *(*GetPrinter)(void *dialog);
  void *(*GetPageSetup)(void *dialog);
  int (*Run)(void *dialog);
  void (*Destroy)(void *widget);
  gboolean (*AcceptsPdf)(void *printer);
  const char *(*PrinterName)(void *printer);
  void *(*JobNew)(const char *title, void *printer, void *settings,
                  void *pageSetup);
  gboolean (*SetSourceFile)(void *job, const char *file, GError **error);
  void (*Send)(void *job, JobDone done, void *data, void (*destroy)(void *));
  gboolean (*EventsPending)();
  gboolean (*Iterate)(gboolean blocking);
  void (*Unref)(void *object);
  void (*ErrorFree)(GError *error);
  bool Ok = false;
};

template <typename T> bool Find(void *library, const char *name, T &out) {
  out = reinterpret_cast<T>(dlsym(library, name));
  return out != nullptr;
}

Gtk &GetGtk() {
  static Gtk gtk = [] {
    Gtk g;
    void *library = dlopen("libgtk-3.so.0", RTLD_NOW | RTLD_GLOBAL);
    void *glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    void *gobject = dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!library || !glib || !gobject)
      return g;
    g.Ok = Find(library, "gtk_init_check", g.InitCheck) &&
           Find(library, "gtk_print_unix_dialog_new", g.DialogNew) &&
           Find(library, "gtk_print_unix_dialog_set_manual_capabilities",
                g.SetCapabilities) &&
           Find(library, "gtk_print_unix_dialog_set_current_page",
                g.SetCurrentPage) &&
           Find(library, "gtk_print_unix_dialog_set_settings", g.SetSettings) &&
           Find(library, "gtk_print_unix_dialog_get_settings", g.GetSettings) &&
           Find(library, "gtk_print_unix_dialog_get_selected_printer",
                g.GetPrinter) &&
           Find(library, "gtk_print_unix_dialog_get_page_setup",
                g.GetPageSetup) &&
           Find(library, "gtk_dialog_run", g.Run) &&
           Find(library, "gtk_widget_destroy", g.Destroy) &&
           Find(library, "gtk_printer_accepts_pdf", g.AcceptsPdf) &&
           Find(library, "gtk_printer_get_name", g.PrinterName) &&
           Find(library, "gtk_print_job_new", g.JobNew) &&
           Find(library, "gtk_print_job_set_source_file", g.SetSourceFile) &&
           Find(library, "gtk_print_job_send", g.Send) &&
           Find(library, "gtk_events_pending", g.EventsPending) &&
           Find(library, "gtk_main_iteration_do", g.Iterate) &&
           Find(gobject, "g_object_unref", g.Unref) &&
           Find(glib, "g_error_free", g.ErrorFree) &&
           g.InitCheck(nullptr, nullptr);
    return g;
  }();
  return gtk;
}

constexpr int ResponseOk = -5;          // GTK_RESPONSE_OK
constexpr int CapabilityPdf = 1 << 5;   // GTK_PRINT_CAPABILITY_GENERATE_PDF

void *s_Settings = nullptr; // The last dialog's choices, offered again
bool s_Sending = false;
bool s_Done = false, s_Failed = false;
std::string s_Message;

void Pump(Gtk &gtk) {
  while (gtk.EventsPending())
    gtk.Iterate(0);
}

} // namespace

Result Print(const std::filesystem::path &file, const std::string &title,
             uint32_t currentPage, std::string &error) {
  Gtk &gtk = GetGtk();
  if (!gtk.Ok) {
    error = "Printing needs GTK 3, which couldn't be loaded";
    return Result::Failed;
  }
  if (s_Sending) {
    error = "Still sending the last document to the printer";
    return Result::Failed;
  }

  void *dialog = gtk.DialogNew("Print", nullptr);
  // The document is a PDF already; the printing system does the rest.
  gtk.SetCapabilities(dialog, CapabilityPdf);
  gtk.SetCurrentPage(dialog, static_cast<int>(currentPage));
  if (s_Settings)
    gtk.SetSettings(dialog, s_Settings);
  const int response = gtk.Run(dialog);

  Result result = Result::Cancelled;
  if (response == ResponseOk) {
    void *printer = gtk.GetPrinter(dialog);
    void *settings = gtk.GetSettings(dialog); // A new reference
    void *pageSetup = gtk.GetPageSetup(dialog);
    if (s_Settings)
      gtk.Unref(s_Settings);
    s_Settings = settings;

    if (!printer) {
      error = "No printer was chosen";
      result = Result::Failed;
    } else if (!gtk.AcceptsPdf(printer)) {
      error = std::string(gtk.PrinterName(printer)) +
              " doesn't accept PDF documents";
      result = Result::Failed;
    } else {
      void *job = gtk.JobNew(title.c_str(), printer, settings, pageSetup);
      GError *gerror = nullptr;
      if (!gtk.SetSourceFile(job, file.c_str(), &gerror)) {
        error = gerror && gerror->Message ? gerror->Message
                                          : "The document couldn't be read";
        if (gerror)
          gtk.ErrorFree(gerror);
        gtk.Unref(job);
        result = Result::Failed;
      } else {
        s_Sending = true;
        s_Done = s_Failed = false;
        gtk.Send(
            job,
            [](void *job, void *, const GError *gerror) {
              s_Sending = false;
              s_Done = true;
              s_Failed = gerror != nullptr;
              s_Message = gerror && gerror->Message
                              ? std::string("Printing failed: ") +
                                    gerror->Message
                              : "Sent to the printer";
              GetGtk().Unref(job);
            },
            nullptr, nullptr);
        result = Result::Sent;
      }
    }
  }
  gtk.Destroy(dialog);
  Pump(gtk); // So the dialog goes away now
  return result;
}

bool IsSending() { return s_Sending; }

bool Poll(std::string &message, bool &failed) {
  if (s_Sending)
    Pump(GetGtk());
  if (!s_Done)
    return false;
  s_Done = false;
  message = s_Message;
  failed = s_Failed;
  return true;
}

} // namespace DocumentViewer::Printing
