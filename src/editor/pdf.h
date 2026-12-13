#pragma once
// PDF export (ADR-0023): pages are drawn by the same DocView code as on screen into a Direct2D command list,
// which is streamed into a PDF writer. Text stays text (embedded subset fonts, copyable through ToUnicode).
#include "core/base.h"
#include "doc/model.h"
#include "doc/profile.h"
#include "ui/gfx.h"

#include <functional>

namespace sc::editor {

// d: the document as it should come out (template fields already filled, meta = what to write).
// profile: the look to use; with printColors a dark theme comes out on white paper (ADR-0006).
bool exportPdf(const doc::Document& d, const doc::Profile& profile, bool printColors, ui::Gfx& g, Bytes& out);

// A dark theme as it comes out on paper: white sheet, readable colours (ADR-0006).
doc::Profile printProfile(const doc::Profile& p);

// Printing (ADR-0023): the system print dialog, then the same page drawing through Direct2D's print control
// (vector output, landscape pages printed landscape). Returns false with a reason when it could not print;
// a cancelled dialog returns true with cancelled set.
struct PrintResult { bool ok = false, cancelled = false; int pages = 0; std::wstring printer, error; };
PrintResult printDocument(HWND owner, const doc::Document& d, const doc::Profile& profile, ui::Gfx& g, int currentPage, const std::wstring& jobName,
                          std::function<void(ui::Gfx&, int, float, float, float)> pageBackground = nullptr);

}  // namespace sc::editor
