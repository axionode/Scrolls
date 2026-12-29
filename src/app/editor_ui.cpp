// Editor screen: toolbar, find bar, properties panel, import report, status bar, context menu (ADR-0002).
#include <windows.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "editor/spell.h"
#include "core/text.h"
#include "doc/lists.h"
#include "editor/fonts.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

const S kStyleNames[] = {S::StyleNormal, S::StyleTitle, S::StyleH1, S::StyleH2, S::StyleH3, S::StyleH4, S::StyleH5, S::StyleH6,
                         S::StyleQuote, S::StyleCode};
const int kSizes[] = {8, 9, 10, 11, 12, 13, 14, 16, 18, 20, 22, 24, 28, 32, 36, 48, 72};
const auto& kTextColors = kInkPalette;   // the same calm set as for lines (ADR-0028)
const uint32_t kMarkColors[] = {0xFFF2A8, 0xC6F0C2, 0xBFE3FF, 0xFFD3E2, 0xFFDDB3, 0xE0E0E0};

std::wstring tip(S name, const wchar_t* keys, S desc) {
    std::wstring t = tr(name);
    if (keys && *keys) t += std::wstring(L"   ") + keys;
    t += L"\n";
    t += tr(desc);
    return t;
}

struct Counts { uint64_t rev = 0; int words = 0, chars = 0; };

}  // namespace

// ---------------------------------------------------------------- small drawn glyphs

static void glyphAlign(Gfx& g, const Rect& r, int kind, Color c) {
    float x0 = r.x + 3, w = r.w - 6;
    float ws[4] = {w, w * 0.62f, w, w * 0.62f};
    for (int i = 0; i < 4; ++i) {
        float y = r.y + 3 + i * (r.h - 6) / 3;
        float lw = kind == 3 ? w : ws[i];
        float lx = kind == 1 ? x0 + (w - lw) / 2 : kind == 2 ? x0 + w - lw : x0;
        g.line(lx, y, lx + lw, y, c, 1.5f);
    }
}


void App::drawEditor(const Rect& area) {
    OpenDoc* dp = active();
    if (!dp) return;
    OpenDoc& d = *dp;
    if (d.book && d.sheetUi) { drawSheet(area, d); return; }   // spreadsheet mode (ADR-0026)
    editor::DocView& v = d.view;
    Gfx& g = gfx;
    const float tbH = 44, sbH = 28;
    Rect tb{area.x, area.y, area.w, tbH};
    g.fill(tb, night1);
    g.line(tb.x, tb.b() - 0.5f, tb.r(), tb.b() - 0.5f, hairline);

    // ---------------- toolbar
    float x = tb.x + 10, cy = tb.cy();
    // The left group stops where the right group (invisibles, properties, export) begins: in a narrow
    // window the buttons that do not fit are left out (they stay in the menus) instead of being drawn
    // over each other.
    const float limit = tb.r() - 10 - 4 * 32 - 6;   // four buttons at the right
    bool full = false, lastItem = false;
    // every button but the last one leaves room for the "more" button that lists what did not fit
    auto room = [&](float w) { if (!full && x + w > limit - (lastItem ? 0 : 32)) full = true; return !full; };
    // What does not fit goes under the "more" button; a pick from that list presses the button by its key.
    std::string picked;
    {
        int res;
        if (ctx.takeListResult(makeId("tb-more"), res) && res >= 0 && res < (int)tbOverflow_.size()) picked = tbOverflow_[(size_t)res];
    }
    std::vector<std::pair<std::string, std::wstring>> more;
    auto hidden = [&](const char* key, const std::wstring& name) {
        size_t cut = std::min(name.find(L'\n'), name.find(L"   "));
        more.push_back({key, name.substr(0, cut)});
        return picked == key;
    };
    auto ib = [&](const char* key, Icon icon, bool selected, const std::wstring& tipText, float size = 16) -> bool {
        if (!room(30)) return hidden(key, tipText);
        Rect r{x, cy - 15, 30, 30};
        bool clicked = iconButton(ctx, makeId(key), r, icon, selected ? look.accent : snow2, selected, size);
        ctx.tooltip(r, tipText);
        x += 32;
        return clicked;
    };
    auto drawnBtn = [&](const char* key, bool selected, const std::wstring& tipText, const std::function<void(const Rect&, Color)>& paint) -> bool {
        if (!room(30)) return hidden(key, tipText);
        Rect r{x, cy - 15, 30, 30};
        bool clicked = hoverArea(ctx, makeId(key), r, radiusS, night3, selected, night3);
        paint(r, selected ? look.accent : snow2);
        ctx.tooltip(r, tipText);
        x += 32;
        return clicked;
    };
    auto divider = [&]() { if (!room(7)) return; g.line(x + 2, cy - 12, x + 2, cy + 12, hairlineStrong); x += 7; };

    if (ib("tb-save", Icon::Download, false, tip(S::CmdSave, L"Ctrl+S", S::TipSave))) runCommand(CmdSaveDoc);
    if (ib("tb-undo", Icon::Return, false, tip(S::Undo, L"Ctrl+Z", S::TipUndo))) v.undo();
    if (ib("tb-redo", Icon::Repeat, false, tip(S::CmdRedo, L"Ctrl+Y", S::TipRedo))) v.redo();
    divider();

    if (d.pdfMode) {
        // PDF mode (ADR-0024): no text tools, only facsimiles and the page as it is
        if (ib("tb-fax", Icon::Stamp, facsimileOpen, tr(S::TipFacsimile))) runCommand(CmdInsertFacsimile);
        if (ib("tb-print", Icon::FileMd, false, tip(S::CmdPrint, L"Ctrl+P", S::CmdPrint))) runCommand(CmdPrintDlg);
        divider();
        {
            float bw = buttonWidth(ctx, tr(S::PdfEditAsDoc));
            Rect eb{x, cy - 15, bw, 30};
            if (button(ctx, makeId("tb-pdf-edit"), eb, tr(S::PdfEditAsDoc), Btn::Primary)) runCommand(CmdPdfToDoc);
            ctx.tooltip(eb, tr(S::TipPdfEditAsDoc));
            x = eb.r() + 10;
        }
        Rect br{x, cy - 13, g.measure(tr(S::PdfModeBadge), Font::Small) + 24, 26};
        g.fillRound(br, radiusS, purple.withAlpha(0.2f));
        g.text(tr(S::PdfModeBadge), br, Font::Small, snow1, Align::Center);
        x = br.r() + 10;
        g.text(tr(S::PdfModeHint), {x, cy - 13, std::max(0.0f, tb.r() - x - 200), 26}, Font::Caption, snow3);
    } else {
    const doc::Block* cb = v.caretBlock();
    doc::ResolvedChar rc = v.caretResolved();
    // style
    {
        std::vector<DropItem> items;
        for (auto s : kStyleNames) items.push_back({tr(s)});
        int sel = cb ? (int)cb->style : 0;
        Rect r{x, cy - 15, 118, 30};
        if (dropdown(ctx, makeId("tb-style"), r, items, sel)) v.setStyle((doc::StyleId)sel);
        ctx.tooltip(r, tip(S::TipStyle, L"Ctrl+Alt+1..3", S::TipStyle).substr(0, std::wstring(tr(S::TipStyle)).size()));
        x += 124;
    }
    // font
    {
        editor::Fonts& F = editor::fonts();
        std::vector<std::wstring> fams;
        for (auto& f : F.builtin()) fams.push_back(f);
        for (auto& f : F.system()) if (std::find(fams.begin(), fams.end(), f) == fams.end()) fams.push_back(f);
        std::wstring cur = fromUtf8(rc.font);
        if (std::find(fams.begin(), fams.end(), cur) == fams.end()) fams.push_back(cur);
        std::vector<DropItem> items;
        int sel = 0;
        for (size_t i = 0; i < fams.size(); ++i) {
            DropItem it{fams[i]};
            items.push_back(it);
            if (fams[i] == cur) sel = (int)i;
        }
        Rect r{x, cy - 15, 138, 30};
        int before = sel;
        if (dropdown(ctx, makeId("tb-font"), r, items, sel) && sel != before) {
            std::string fam = toUtf8(fams[(size_t)sel]);
            v.setCharFmt([fam](doc::CharFmt& f) { f.font = fam; });
        }
        ctx.tooltip(r, tr(S::TipFont));
        x += 144;
    }
    // size
    {
        std::vector<DropItem> items;
        int sel = -1;
        int curPt = (int)std::lround(rc.size / 20.0);
        for (size_t i = 0; i < sizeof(kSizes) / sizeof(kSizes[0]); ++i) {
            items.push_back({std::to_wstring(kSizes[i])});
            if (kSizes[i] == curPt) sel = (int)i;
        }
        Rect r{x, cy - 15, 66, 30};
        int before = sel;
        if (dropdown(ctx, makeId("tb-size"), r, items, sel, std::to_wstring(curPt)) && sel != before && sel >= 0) {
            int32_t sz = kSizes[sel] * 20;
            v.setCharFmt([sz](doc::CharFmt& f) { f.size = sz; });
        }
        ctx.tooltip(r, tr(S::TipSize));
        x += 72;
    }
    divider();
    if (drawnBtn("tb-b", rc.bold, tip(S::CmdBold, L"Ctrl+B", S::TipBold), [&](const Rect& r, Color c) {
            g.text(L"B", r, Font::Subtitle, c, Align::Center);
        }))
        v.toggleChar(&doc::CharFmt::bold);
    if (drawnBtn("tb-i", rc.italic, tip(S::CmdItalic, L"Ctrl+I", S::TipItalic), [&](const Rect& r, Color c) {
            g.line(r.cx() + 2.5f, r.y + 8, r.cx() - 2.5f, r.b() - 8, c, 1.8f);
            g.line(r.cx() - 0.5f, r.y + 8, r.cx() + 5.5f, r.y + 8, c, 1.5f);
            g.line(r.cx() - 5.5f, r.b() - 8, r.cx() + 0.5f, r.b() - 8, c, 1.5f);
        }))
        v.toggleChar(&doc::CharFmt::italic);
    if (drawnBtn("tb-u", rc.underline, tip(S::CmdUnderline, L"Ctrl+U", S::TipUnderline), [&](const Rect& r, Color c) {
            g.text(L"U", {r.x, r.y - 2, r.w, r.h}, Font::BodyStrong, c, Align::Center);
            g.line(r.cx() - 5, r.b() - 8, r.cx() + 5, r.b() - 8, c, 1.4f);
        }))
        v.toggleChar(&doc::CharFmt::underline);
    if (drawnBtn("tb-s", rc.strike, tip(S::CmdStrike, L"Ctrl+Shift+5", S::TipStrike), [&](const Rect& r, Color c) {
            g.text(L"S", r, Font::BodyStrong, c, Align::Center);
            g.line(r.cx() - 6, r.cy() + 0.5f, r.cx() + 6, r.cy() + 0.5f, c, 1.4f);
        }))
        v.toggleChar(&doc::CharFmt::strike);
    // text colour
    if (room(30)) {
        Rect r{x, cy - 15, 30, 30};
        Id id = makeId("tb-color");
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            DropItem a{tr(S::ColorAuto)};
            items.push_back(a);
            // names, not codes: the list is read by a person choosing a colour
            static const S names[] = {S::InkBlack, S::InkGraphite, S::InkSlate, S::InkGrey, S::InkSilver, S::InkNavy, S::InkSteel, S::InkPine,
                                      S::InkOchre, S::InkBrick, S::InkWine, S::InkPlum, S::InkWhite};
            for (size_t k = 0; k < std::size(kTextColors); ++k) { DropItem it{tr(names[k])}; it.color = rgb(kTextColors[k]); items.push_back(it); }
            ctx.openList(id, r, items, -1, 210);
        }
        int res;
        if (ctx.takeListResult(id, res)) {
            int64_t col = res <= 0 ? -1 : (int64_t)kTextColors[res - 1];
            v.setCharFmt([col](doc::CharFmt& f) { f.color = col; });
        }
        g.text(L"A", {r.x, r.y - 3, r.w, r.h}, Font::BodyStrong, snow2, Align::Center);
        uint32_t cc = v.caretFormat().color >= 0 ? (uint32_t)v.caretFormat().color : 0x000000;
        g.fillRound({r.cx() - 7, r.b() - 9, 14, 3}, 1, cc == 0 ? snow2 : rgb(cc));
        ctx.tooltip(r, tr(S::TipColor));
        x += 32;
    }
    // highlight
    if (room(30)) {
        Rect r{x, cy - 15, 30, 30};
        Id id = makeId("tb-mark");
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            items.push_back({tr(S::HighlightNone)});
            for (uint32_t c : kMarkColors) { DropItem it{L" "}; it.color = rgb(c); items.push_back(it); }
            ctx.openList(id, r, items, -1, 140);
        }
        int res;
        if (ctx.takeListResult(id, res)) {
            int64_t col = res <= 0 ? -1 : (int64_t)kMarkColors[res - 1];
            v.setCharFmt([col](doc::CharFmt& f) { f.highlight = col; });
        }
        g.icon(Icon::Pencil, {r.cx() - 8, r.cy() - 10, 16, 16}, snow2, 1.5f);
        int64_t hc = v.caretFormat().highlight;
        g.fillRound({r.cx() - 7, r.b() - 9, 14, 3}, 1, hc >= 0 ? rgb((uint32_t)hc) : night4);
        ctx.tooltip(r, tr(S::TipHighlight));
        x += 32;
    }
    divider();
    doc::ResolvedPara rp = cb ? doc::resolvePara(v.profile(), *cb) : doc::ResolvedPara{};
    S alignTips[] = {S::TipAlignLeft, S::TipAlignCenter, S::TipAlignRight, S::TipJustify};
    const wchar_t* alignKeys[] = {L"Ctrl+L", L"Ctrl+E", L"Ctrl+R", L"Ctrl+J"};
    for (int a = 0; a < 4; ++a) {
        char key[16];
        snprintf(key, sizeof(key), "tb-al%d", a);
        if (drawnBtn(key, (int)rp.align == a, std::wstring(tr(alignTips[a])) + L"   " + alignKeys[a], [&](const Rect& r, Color c) {
                glyphAlign(g, r.inset(7, 8), a, c);
            }))
            v.setAlign((doc::Align)a);
    }
    // line spacing: the usual values, then the window with everything about the paragraph
    if (room(30)) {
        Rect r{x, cy - 15, 30, 30};
        Id id = makeId("tb-ls");
        const int n = (int)std::size(kLineSpacings);
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            int cur = -1;
            for (int i = 0; i < n; ++i) {
                items.push_back({lineSpacingLabel(kLineSpacings[i])});
                if (cb && rp.lineSpacing == kLineSpacings[i]) cur = i;
            }
            items.push_back({tr(S::CmdParagraph)});
            ctx.openList(id, r, items, cur, 150);
        }
        int res;
        if (ctx.takeListResult(id, res)) {
            if (res >= 0 && res < n) v.setLineSpacing(kLineSpacings[res]);
            else if (res == n) runCommand(CmdFmtParagraph);
        }
        // three lines and an arrow up and down
        float lx = r.x + 13, ax = r.x + 8;
        for (int i = 0; i < 3; ++i) g.line(lx, r.y + 9 + i * 6.0f, r.r() - 6, r.y + 9 + i * 6.0f, snow2, 1.5f);
        g.line(ax, r.y + 8, ax, r.b() - 8, snow2, 1.2f);
        g.line(ax - 2.5f, r.y + 10.5f, ax, r.y + 8, snow2, 1.2f);
        g.line(ax + 2.5f, r.y + 10.5f, ax, r.y + 8, snow2, 1.2f);
        g.line(ax - 2.5f, r.b() - 10.5f, ax, r.b() - 8, snow2, 1.2f);
        g.line(ax + 2.5f, r.b() - 10.5f, ax, r.b() - 8, snow2, 1.2f);
        ctx.tooltip(r, tr(S::TipLineSpacing));
        x += 32;
    }
    divider();
    bool bul = cb && cb->list.kind == doc::ListKind::Bullet, num = cb && cb->list.kind == doc::ListKind::Decimal;
    if (ib("tb-bul", Icon::List, bul, tr(S::TipBullets))) v.toggleList(doc::ListKind::Bullet);
    if (ib("tb-num", Icon::ListOrdered, num, tr(S::TipNumbers))) v.toggleList(doc::ListKind::Decimal);
    if (ib("tb-out", Icon::ChevsLeft, false, tr(S::TipIndentLess), 14)) v.indent(-1);
    if (ib("tb-in", Icon::ChevsRight, false, tr(S::TipIndentMore), 14)) v.indent(1);
    if (ib("tb-sep", Icon::Minus, false, tr(S::TipSeparator))) v.insertBlock(doc::BlockKind::Separator);
    if (ib("tb-table", Icon::Grid, v.inTable(), tr(S::TipTable))) runCommand(CmdInsertTable);
    if (ib("tb-image", Icon::Image, v.imageSelected(), tr(S::TipImage))) runCommand(CmdInsertImage);
    if (ib("tb-fax", Icon::Stamp, facsimileOpen, tr(S::TipFacsimile))) runCommand(CmdInsertFacsimile);
    divider();
    // the three key functions get labelled buttons (ADR-0007, ADR-0008)
    if (!full && x + 3 * 32 + 30 <= limit) lastItem = true;   // all of them fit as icons: no "more" button to keep room for
    int labelsLeft = 3;
    auto labelBtn = [&](const char* key, const std::wstring& label, Icon icon, Color col, const std::wstring& tipText) -> bool {
        float w = g.measure(label, Font::Small) + 38;
        --labelsLeft;
        bool labelled = !full && x + w + 6 + labelsLeft * 32 + 30 <= limit;   // a label only when the buttons after it still fit   // a label only when the buttons after it still fit   // no room for the label: the icon alone (the tooltip names it)
        if (!labelled) w = 30;
        if (!room(w)) return hidden(key, label);
        Rect r{x, cy - 15, w, 30};
        bool clicked = hoverArea(ctx, makeId(key), r, radiusS, night3);
        g.strokeRound(r, radiusS, hairline);
        g.icon(icon, {labelled ? r.x + 9 : r.cx() - 8, r.cy() - 8, 16, 16}, col, 1.6f);
        if (labelled) g.text(label, {r.x + 30, r.y, w - 34, r.h}, Font::Small, snow1);
        ctx.tooltip(r, tipText);
        x += w + (labelled ? 6 : 2);
        return clicked;
    };
    if (labelBtn("tb-clean-a", tr(S::CleanupModeA), Icon::Sparkle, frost, tip(S::CmdCleanText, L"Ctrl+Alt+T", S::TipCleanText))) runCommand(CmdToolCleanText);
    if (labelBtn("tb-clean-b", tr(S::CleanupModeB), Icon::Sparkle, green, tip(S::CmdCleanKeep, L"Ctrl+Alt+K", S::TipCleanKeep))) runCommand(CmdToolCleanKeep);
    if (labelBtn("tb-lists", tr(S::CmdListsToDash), Icon::List, blue, tip(S::CmdListsToDash, L"Ctrl+Alt+D", S::TipListsToDash))) runCommand(CmdToolListsToDash);
    lastItem = true;
    if (ib("tb-clean-dlg", Icon::Sliders, false, tr(S::CmdCleanDialog))) runCommand(CmdToolCleanDlg);
    }
    if (!more.empty()) {
        Rect r{std::min(x, limit - 30), cy - 15, 30, 30};
        Id id = makeId("tb-more");
        if (hoverArea(ctx, id, r, radiusS, night3)) {
            std::vector<DropItem> items;
            tbOverflow_.clear();
            for (auto& m : more) { items.push_back({m.second}); tbOverflow_.push_back(m.first); }
            ctx.openList(id, r, items, -1, 280);
        }
        g.icon(Icon::Dots, {r.cx() - 8, r.cy() - 8, 16, 16}, snow2, 1.6f);
        ctx.tooltip(r, tr(S::TipMore));
        x = r.r() + 2;
    }
    // right side: profile, invisibles, properties, export
    {
        float rx = tb.r() - 10;
        auto rib = [&](const char* key, Icon icon, bool selected, const std::wstring& tipText) -> bool {
            rx -= 32;
            Rect r{rx, cy - 15, 30, 30};
            bool clicked = iconButton(ctx, makeId(key), r, icon, selected ? look.accent : snow2, selected, 16);
            ctx.tooltip(r, tipText);
            return clicked;
        };
        if (rib("tb-export", Icon::Upload, false, tip(S::CmdExport, L"Ctrl+Shift+E", S::TipExport))) runCommand(CmdExportDlg);
        if (rib("tb-props", Icon::Tag, propertiesOpen, tr(S::TipProperties))) runCommand(CmdToolProperties);
        rx -= 32;
        Rect ir{rx, cy - 15, 30, 30};
        if (hoverArea(ctx, makeId("tb-inv"), ir, radiusS, night3, v.invisibles, night3)) runCommand(CmdViewInvisibles);
        g.text(L"¶", ir, Font::Subtitle, v.invisibles ? look.accent : snow2, Align::Center);
        ctx.tooltip(ir, tip(S::CmdInvisibles, L"Ctrl+Shift+8", S::TipInvisibles));
        {
            // the sheet theme: one button with a small sheet in the colour of the paper (also in the View menu)
            rx -= 32;
            Rect r{rx, cy - 15, 30, 30};
            bool dark = d.doc.profile == doc::ProfileMode::Custom;
            if (hoverArea(ctx, makeId("tb-theme"), r, radiusS, night3, dark, night3)) runCommand(dark ? CmdViewThemeClassic : CmdViewThemeCustom);
            Rect sw{r.cx() - 6, r.cy() - 8, 12, 16};
            g.fillRound(sw, 2, rgb(v.profile().paper));
            g.strokeRound(sw, 2, dark ? look.accent : snow2);
            for (int i = 0; i < 3; ++i) g.line(sw.x + 3, sw.y + 4.5f + i * 3.5f, sw.r() - 3, sw.y + 4.5f + i * 3.5f, rgb(v.profile().text), 1.0f);
            ctx.tooltip(r, tr(S::TipThemeToggle));
        }
    }

    // ---------------- layout below the toolbar
    float y = tb.b();
    Rect statusR{area.x, area.b() - sbH, area.w, sbH};
    float panelW = (propertiesOpen || facsimileOpen) ? 330 : 0;
    Rect content{area.x, y, area.w - panelW, statusR.y - y};

    // find bar
    if (findOpen) {
        Rect fb{content.x, content.y, content.w, replaceOpen ? 84.0f : 46.0f};
        g.fill(fb, night1);
        g.line(fb.x, fb.b() - 0.5f, fb.r(), fb.b() - 0.5f, hairline);
        float fx = fb.x + 12;
        Rect ff{fx, fb.y + 8, 280, 30};
        FieldOpts fo;
        fo.icon = Icon::Search;
        FieldResult fr = textField(ctx, makeId("find-field"), ff, findText, tr(S::FindPh), fo);
        // matches
        static uint64_t lastRev = 0;
        static std::wstring lastText;
        static bool lastCase = false;
        static std::vector<std::pair<doc::Pos, doc::Pos>> matches;
        static int cur = -1;
        static void* lastDoc = nullptr;
        auto pattern = [&]() {
            std::wstring p = findText;
            auto rep = [&](const wchar_t* a, wchar_t b) { for (size_t k; (k = p.find(a)) != std::wstring::npos;) p.replace(k, 2, 1, b); };
            rep(L"^t", L'\t');
            rep(L"^s", (wchar_t)0x00A0);
            rep(L"^l", (wchar_t)0x2028);
            return p;
        };
        if (lastRev != v.rev() || lastText != findText || lastCase != findCase || lastDoc != dp) {
            matches.clear();
            std::wstring p = pattern();
            if (!p.empty()) {
                std::wstring pl = findCase ? p : lower(p);
                for (size_t i = 0; i < d.doc.blocks.size(); ++i) {
                    const doc::Block& b = d.doc.blocks[i];
                    if (!b.isText()) continue;
                    std::wstring t = wideOf(b.text);
                    if (!findCase) t = lower(t);
                    for (size_t k = 0; (k = t.find(pl, k)) != std::wstring::npos; k += std::max<size_t>(1, pl.size()))
                        matches.push_back({doc::Pos{(int)i, (int)k}, doc::Pos{(int)i, (int)(k + pl.size())}});
                }
            }
            if (cur >= (int)matches.size()) cur = -1;
            lastRev = v.rev();
            lastText = findText;
            lastCase = findCase;
            lastDoc = dp;
            v.highlights = matches;
        }
        auto go = [&](int dir) {
            if (matches.empty()) return;
            doc::Pos caret = v.sel.end();
            if (dir > 0) {
                cur = 0;
                for (size_t k = 0; k < matches.size(); ++k)
                    if (caret <= matches[k].first && !(v.sel.start() == matches[k].first)) { cur = (int)k; break; }
            } else {
                cur = (int)matches.size() - 1;
                for (size_t k = matches.size(); k-- > 0;)
                    if (matches[k].first < v.sel.start()) { cur = (int)k; break; }
            }
            v.setSelection(doc::Sel(matches[(size_t)cur].first, matches[(size_t)cur].second));
        };
        if (fr.submitted) go(ctx.in.shift ? -1 : 1);
        fx += 288;
        Rect up{fx, fb.y + 8, 30, 30}, dn{fx + 32, fb.y + 8, 30, 30};
        if (iconButton(ctx, makeId("find-prev"), up, Icon::ChevUp, snow2, false, 14)) go(-1);
        ctx.tooltip(up, tr(S::FindPrev));
        if (iconButton(ctx, makeId("find-next"), dn, Icon::ChevDown, snow2, false, 14)) go(1);
        ctx.tooltip(dn, tr(S::FindNext));
        fx += 70;
        bool cs = findCase;
        if (checkbox(ctx, makeId("find-case"), {fx, fb.y + 12, 150, 22}, cs, tr(S::FindCase))) findCase = cs;
        fx += 160;
        std::wstring cnt = findText.empty() ? L"" : (matches.empty() ? std::wstring(tr(S::FindNone)) : trf(S::FindCount, std::to_wstring(matches.size())));
        g.text(cnt, {fx, fb.y + 8, 160, 30}, Font::Caption, matches.empty() && !findText.empty() ? red : snow3);
        g.text(tr(S::FindHint), {fx + 160, fb.y + 8, std::max(0.0f, fb.r() - fx - 210), 30}, Font::Tiny, snow3);
        Rect close{fb.r() - 40, fb.y + 8, 30, 30};
        if (iconButton(ctx, makeId("find-close"), close, Icon::Close, snow3, false, 14) || (ctx.focus == makeId("find-field") && ctx.consumeKey(VK_ESCAPE))) {
            findOpen = false;
            v.highlights.clear();
            ctx.focus = 0;
        }
        if (replaceOpen) {
            Rect rf{fb.x + 12, fb.y + 46, 280, 30};
            textField(ctx, makeId("replace-field"), rf, replaceText, tr(S::ReplacePh));
            float bx = fb.x + 300;
            float w1 = buttonWidth(ctx, tr(S::ReplaceOne));
            if (button(ctx, makeId("replace-one"), {bx, fb.y + 46, w1, 30}, tr(S::ReplaceOne), Btn::Secondary) && !matches.empty()) {
                bool onMatch = false;
                for (auto& m : matches) if (doc::Sel(m.first, m.second) == doc::Sel(v.sel.start(), v.sel.end())) onMatch = true;
                if (onMatch) v.typeText(textOfWide(replaceText));
                go(1);
            }
            bx += w1 + 8;
            float w2 = buttonWidth(ctx, tr(S::ReplaceAll));
            if (button(ctx, makeId("replace-all"), {bx, fb.y + 46, w2, 30}, tr(S::ReplaceAll), Btn::Secondary) && !matches.empty()) {
                // one undo step for all replacements
                int first = matches.front().first.block, last = matches.back().first.block;
                std::vector<doc::Block> blocks(d.doc.blocks.begin() + first, d.doc.blocks.begin() + last + 1);
                Text rep = textOfWide(replaceText);
                for (size_t k = matches.size(); k-- > 0;) {
                    doc::Block& b = blocks[(size_t)(matches[k].first.block - first)];
                    doc::CharFmt f = doc::fmtAt(b, matches[k].first.off + 1);
                    doc::eraseText(b, matches[k].first.off, matches[k].second.off);
                    doc::insertText(b, matches[k].first.off, rep, f);
                }
                size_t n = matches.size();
                v.apply(doc::editReplaceRange(d.doc, first, last, std::move(blocks), v.sel));
                showToast(trf(S::ReplacedN, std::to_wstring(n)));
            }
        }
        content.y = fb.b();
        content.h = statusR.y - content.y;
    }

    // import report banner
    if (!d.report.notes.empty() && !d.reportShown) {
        Rect bn{content.x + 16, content.y + 10, content.w - 32, 36};
        g.fillRound(bn, radiusM, night3);
        std::wstring txt = tr(S::ImportSimplified);
        for (auto& n : d.report.notes) {
            size_t c = n.find(':');
            std::wstring label = fromUtf8(n.substr(0, c));
            static const std::pair<const char*, S> map[] = {{"tables", S::Rep_tables}, {"images", S::Rep_images}, {"word_lists", S::Rep_word_lists},
                                                            {"footnotes", S::Rep_footnotes}, {"comments", S::Rep_comments}, {"revisions", S::Rep_revisions},
                                                            {"textboxes", S::Rep_textboxes}, {"fields", S::Rep_fields}, {"shapes", S::Rep_shapes},
                                                            {"headers", S::Rep_headers}};
            for (auto& [k, s] : map) if (n.substr(0, c) == k) label = tr(s);
            txt += L" " + label + L" (" + fromUtf8(n.substr(c + 1)) + L");";
        }
        if (!txt.empty() && txt.back() == L';') txt.pop_back();
        g.icon(Icon::Info, {bn.x + 12, bn.cy() - 8, 16, 16}, frost);
        g.text(txt, {bn.x + 36, bn.y, bn.w - 120, bn.h}, Font::Small, snow2);
        float hw = buttonWidth(ctx, tr(S::ImportReportClose));
        if (button(ctx, makeId("report-close"), {bn.r() - hw - 6, bn.y + 4, hw, 28}, tr(S::ImportReportClose), Btn::Ghost)) d.reportShown = true;
        content.y = bn.b() + 4;
        content.h = statusR.y - content.y;
    }

    // editing a template itself: say so plainly (ADR-0011)
    if (!d.templateId.empty()) {
        Rect bn{content.x + 16, content.y + 10, content.w - 32, 36};
        g.fillRound(bn, radiusM, purple.withAlpha(0.18f));
        g.strokeRound(bn, radiusM, purple.withAlpha(0.45f));
        g.icon(Icon::Book, {bn.x + 12, bn.cy() - 8, 16, 16}, purple);
        g.text(tr(S::TplEditingBanner), {bn.x + 36, bn.y, bn.w - 48, bn.h}, Font::Small, snow1);
        content.y = bn.b() + 4;
        content.h = statusR.y - content.y;
    }

    // document
    bool keyboard = !dialog && !ctx.popupOpen() && ctx.focus == 0;
    if (v.hfTipHeader.empty()) {
        v.hfTipHeader = tr(S::HfTipHeader);
        v.hfTipFooter = tr(S::HfTipFooter);
    }
    v.frame(ctx, content, keyboard);
    {
        int sb = -1;
        bool header = true;
        if (v.wantsHeaderFooter(sb, header) && !dialog) showDialog(makeHeaderFooterDialog(*this, d, sb, !header));
        if (v.wantsRuleDialog() && !dialog && !v.readOnly) showDialog(makeRuleDialog(*this, d));
    }
    float mx, my;
    drawFloatBar(*this, d, content);
    if (v.wantsFloatMenu(mx, my)) ctx.openMenu(makeId("doc-menu"), mx, my, floatMenu(d));
    if (v.wantsContextMenu(mx, my)) {
        std::vector<MenuItem> items;
        auto add = [&](S s, int cmd, Icon ic, const wchar_t* keys) {
            MenuItem m;
            m.text = tr(s);
            m.cmd = cmd;
            m.icon = ic;
            m.hint = keys ? keys : L"";
            items.push_back(m);
        };
        // spelling suggestions for the word under the click
        spellWord_.clear();
        spellSuggest_.clear();
        spellBlock_ = -1;
        if (editor::speller().enabled && editor::speller().ready() && v.sel.empty()) {
            const doc::Block* b = v.caretBlock();
            int s0 = 0, e0 = 0;
            if (b && b->isText() && editor::spellWordAt(b->text, v.sel.focus.off, s0, e0)) {
                bool bad = false;
                for (auto& r : editor::speller().check(*b)) if (r.a <= s0 && e0 <= r.e) { bad = true; s0 = r.a; e0 = r.e; }
                if (bad) {
                    spellWord_ = b->text.substr((size_t)s0, (size_t)(e0 - s0));
                    spellWord_.erase(std::remove(spellWord_.begin(), spellWord_.end(), (char16_t)0x00AD), spellWord_.end());   // soft hyphens are not letters
                    spellSuggest_ = editor::speller().suggest(spellWord_, 6);
                    spellBlock_ = v.sel.focus.block;
                    spellA_ = s0;
                    spellE_ = e0;
                    for (size_t k = 0; k < spellSuggest_.size(); ++k) {
                        MenuItem m;
                        m.text = wideOf(spellSuggest_[k]);
                        m.cmd = CmdSpellBase + (int)k;
                        items.push_back(m);
                    }
                    if (spellSuggest_.empty()) {
                        MenuItem m;
                        m.text = tr(S::SpellNoSuggestions);
                        m.disabled = true;
                        items.push_back(m);
                    }
                    add(S::SpellAddWord, CmdSpellAdd, Icon::Plus, nullptr);
                    add(S::SpellIgnore, CmdSpellIgnore, Icon::None, nullptr);
                    items.push_back(MenuItem::sep());
                }
            }
        }
        if (v.imageSelected()) {
            add(S::ImageToFloat, CmdImageToFloat, Icon::Layers, nullptr);
            add(S::FloatResetSize, CmdImageResetSize, Icon::Repeat, nullptr);
            items.push_back(MenuItem::sep());
        }
        if (v.inTable()) {
            add(S::TblRowAbove, CmdTableRowAbove, Icon::ArrowUp, nullptr);
            add(S::TblRowBelow, CmdTableRowBelow, Icon::ArrowDown, nullptr);
            add(S::TblColLeft, CmdTableColLeft, Icon::ArrowLeft, nullptr);
            add(S::TblColRight, CmdTableColRight, Icon::ArrowRight, nullptr);
            add(S::TblDelRow, CmdTableDelRow, Icon::Minus, nullptr);
            add(S::TblDelCol, CmdTableDelCol, Icon::Minus, nullptr);
            add(S::TblDelete, CmdTableDelete, Icon::Trash, nullptr);
            items.push_back(tableBordersMenu(true));
            add(S::CmdCellsDlg, CmdCellsDialog, Icon::None, nullptr);
            items.push_back(MenuItem::sep());
        }
        add(S::CmdCut, CmdCutSel, Icon::None, L"Ctrl+X");
        add(S::CmdCopy, CmdCopySel, Icon::Copy, L"Ctrl+C");
        add(S::CmdPaste, CmdPasteClip, Icon::None, L"Ctrl+V");
        add(S::CmdPastePlain, CmdPastePlainClip, Icon::None, L"Ctrl+Shift+V");
        add(S::CmdPasteClean, CmdPasteCleanClip, Icon::Sparkle, nullptr);
        items.push_back(MenuItem::sep());
        add(S::CmdParagraph, CmdFmtParagraph, Icon::None, nullptr);
        add(S::CmdRuleCtx, CmdRuleDialog, Icon::Minus, nullptr);
        items.push_back(MenuItem::sep());
        add(S::CmdCleanText, CmdToolCleanText, Icon::Sparkle, L"Ctrl+Alt+T");
        add(S::CmdCleanKeep, CmdToolCleanKeep, Icon::Sparkle, L"Ctrl+Alt+K");
        add(S::CmdListsToDash, CmdToolListsToDash, Icon::List, L"Ctrl+Alt+D");
        ctx.openMenu(makeId("doc-menu"), mx, my, items);
    }

    if (facsimileOpen) drawFacsimilePanel({content.r(), area.y + tbH, panelW, statusR.y - area.y - tbH}, d);
    // properties panel (ADR-0010)
    if (propertiesOpen) {
        Rect pr{content.r(), area.y + tbH, panelW, statusR.y - area.y - tbH};
        g.fill(pr, night1);
        g.line(pr.x + 0.5f, pr.y, pr.x + 0.5f, pr.b(), hairline);
        g.text(tr(S::PanelProperties), {pr.x + 18, pr.y + 12, pr.w - 60, 24}, Font::Subtitle, snow1);
        Rect view{pr.x, pr.y + 46, pr.w, pr.h - 46};
        struct F { const char* key; S label; };
        static const F fields[] = {{"title", S::MetaTitle}, {"subject", S::MetaSubject}, {"author", S::MetaAuthor}, {"keywords", S::MetaKeywords},
                                   {"description", S::MetaDescription}, {"company", S::MetaCompany}, {"manager", S::MetaManager},
                                   {"category", S::MetaCategory}, {"status", S::MetaStatus}, {"language", S::MetaLanguage},
                                   {"created", S::MetaCreated}, {"modified", S::MetaModified}, {"lastModifiedBy", S::MetaLastModifiedBy},
                                   {"revision", S::MetaRevision}, {"version", S::MetaVersion}, {"application", S::MetaApplication},
                                   {"identifier", S::MetaIdentifier}};
        static std::map<std::string, std::wstring> edits;
        static void* editsDoc = nullptr;
        static uint64_t editsRev = 0;
        if (editsDoc != dp || editsRev != v.rev()) {
            edits.clear();
            for (auto& f : fields) edits[f.key] = fromUtf8(d.doc.meta.get(f.key));
            editsDoc = dp;
            editsRev = v.rev();
        }
        float contentH = (float)(sizeof(fields) / sizeof(fields[0])) * 58 + 60 + d.sourceProps.size() * 20 + d.traces.size() * 20 + d.origin.size() * 56 + 220;
        ctx.pushClip(view);
        float off = ctx.scrollBegin(makeId("props-scroll"), view, contentH);
        float py = view.y + 6 - off;
        if (d.doc.meta.empty()) {
            float h = g.wrappedHeight(tr(S::MetaNone), Font::Caption, pr.w - 36);
            g.textWrapped(tr(S::MetaNone), {pr.x + 18, py, pr.w - 36, h + 4}, Font::Caption, snow3);
            py += h + 12;
        }
        for (auto& f : fields) {
            g.text(tr(f.label), {pr.x + 18, py, pr.w - 36, 18}, Font::Caption, snow3);
            Rect fr{pr.x + 18, py + 20, pr.w - 36, 30};
            FieldResult res = textField(ctx, makeId("prop", makeId(f.key)), fr, edits[f.key], L"");
            if (res.blurred || res.submitted) {
                doc::Meta m = d.doc.meta;
                m.set(f.key, toUtf8(edits[f.key]));
                if (!(m == d.doc.meta)) v.apply(doc::editMeta(d.doc, m));
            }
            py += 58;
        }
        if (!d.sourceProps.empty()) {
            py += 8;
            sectionLabel(ctx, {pr.x + 18, py, pr.w - 36, 18}, tr(S::MetaSourceProps));
            py += 24;
            for (auto& [k, val] : d.sourceProps) {
                g.text(fromUtf8(k) + L": " + fromUtf8(val), {pr.x + 18, py, pr.w - 36, 18}, Font::Caption, snow2);
                py += 20;
            }
            float tw = buttonWidth(ctx, tr(S::MetaTakeAll));
            if (button(ctx, makeId("props-take"), {pr.x + 18, py + 4, tw, 30}, tr(S::MetaTakeAll), Btn::Secondary)) {
                doc::Meta m = d.doc.meta;
                for (auto& [k, val] : d.sourceProps)
                    for (int i = 0; i < doc::kMetaKeyCount; ++i)
                        if (k == doc::kMetaKeys[i]) m.set(k, val);
                v.apply(doc::editMeta(d.doc, m));
            }
            py += 44;
        }
        if (!d.traces.empty()) {
            sectionLabel(ctx, {pr.x + 18, py, pr.w - 36, 18}, tr(S::MetaTraces));
            py += 24;
            for (auto& t : d.traces) { g.text(fromUtf8(t), {pr.x + 18, py, pr.w - 36, 18}, Font::Caption, snow3); py += 20; }
            py += 10;
        }
        // where and with what the document was made: only what the file itself says (nothing is looked up online)
        if (!d.path.empty()) {
            sectionLabel(ctx, {pr.x + 18, py, pr.w - 36, 18}, tr(S::OriginTitle));
            py += 24;
            if (d.origin.empty()) {
                float h = g.wrappedHeight(tr(S::OriginNone), Font::Caption, pr.w - 36);
                g.textWrapped(tr(S::OriginNone), {pr.x + 18, py, pr.w - 36, h + 2}, Font::Caption, snow3);
                py += h + 8;
            }
            static const std::pair<const char*, S> labels[] = {
                {"app", S::Origin_app},       {"os", S::Origin_os},         {"user", S::Origin_user},       {"machine", S::Origin_machine},
                {"path", S::Origin_path},     {"lang", S::Origin_lang},     {"ui_lang", S::Origin_ui_lang}, {"decimal", S::Origin_decimal},
                {"tz", S::Origin_tz},         {"printer", S::Origin_printer}, {"gps", S::Origin_gps},       {"camera", S::Origin_camera},
                {"photo_date", S::Origin_photo_date}, {"fonts", S::Origin_fonts}};
            for (auto& [k, v] : d.origin) {
                std::wstring label = fromUtf8(k);
                for (auto& [lk, ls] : labels) if (k == lk) label = tr(ls);
                g.text(label, {pr.x + 18, py, pr.w - 36, 16}, Font::Tiny, snow3);
                py += 16;
                std::wstring val = fromUtf8(v);
                float h = g.wrappedHeight(val, Font::Caption, pr.w - 36);
                g.textWrapped(val, {pr.x + 18, py, pr.w - 36, h + 2}, Font::Caption, k == "gps" ? yellow : snow1);
                py += h + 6;
                if (k == "gps") {
                    float h2 = g.wrappedHeight(tr(S::OriginGpsNote), Font::Tiny, pr.w - 36);
                    g.textWrapped(tr(S::OriginGpsNote), {pr.x + 18, py, pr.w - 36, h2 + 2}, Font::Tiny, snow3);
                    py += h2 + 6;
                }
            }
        }
        ctx.scrollEnd();
        ctx.popClip();
    }

    // ---------------- status bar
    g.fill(statusR, night1);
    g.line(statusR.x, statusR.y + 0.5f, statusR.r(), statusR.y + 0.5f, hairline);
    static Counts counts;
    static void* countsDoc = nullptr;
    if (counts.rev != v.rev() || countsDoc != dp) {
        counts = {v.rev(), 0, 0};
        countsDoc = dp;
        for (auto& b : d.doc.blocks) {
            if (!b.isText()) continue;
            bool inWord = false;
            for (size_t i = 0; i < b.text.size(); ++i) {
                char16_t c = b.text[i];
                bool w = doc::isWordChar(c);
                if (w && !inWord) counts.words++;
                inWord = w;
                if (!isLowSurrogate(c)) counts.chars++;
            }
        }
    }
    float sx = statusR.x + 14;
    std::wstring left = std::wstring(tr(S::StatusPage)) + L" " + std::to_wstring(v.currentPage()) + L" " + tr(S::StatusOf) + L" " +
                        std::to_wstring(v.pageCount()) + L"   ·   " + tr(S::StatusWords) + L" " + std::to_wstring(counts.words) +
                        L"   ·   " + tr(S::StatusChars) + L" " + std::to_wstring(counts.chars);
    if (d.doc.firstSection.landscape) left += lang() == Lang::Ru ? L"   ·   альбомная" : L"   ·   landscape";
    g.text(left, {sx, statusR.y, statusR.w / 2, statusR.h}, Font::Caption, snow3);
    float rx = statusR.r() - 12;
    // zoom
    {
        std::wstring z = std::to_wstring((int)std::lround(v.zoom() * 100)) + L"%";
        Rect plus{rx - 22, statusR.y + 3, 22, 22};
        if (iconButton(ctx, makeId("zoom-in"), plus, Icon::Plus, snow3, false, 12)) v.setZoom(v.zoom() * 1.1f);
        ctx.tooltip(plus, tr(S::ZoomIn));
        Rect zl{plus.x - 50, statusR.y, 48, statusR.h};
        if (hoverArea(ctx, makeId("zoom-reset"), zl, radiusS, night3)) v.setZoom(1.0f);
        g.text(z, zl, Font::Caption, snow2, Align::Center);
        ctx.tooltip(zl, tr(S::TipZoom));
        Rect minus{zl.x - 24, statusR.y + 3, 22, 22};
        if (iconButton(ctx, makeId("zoom-out"), minus, Icon::Minus, snow3, false, 12)) v.setZoom(v.zoom() / 1.1f);
        ctx.tooltip(minus, tr(S::ZoomOut));
        rx = minus.x - 20;
    }
    // save state (ADR-0017)
    {
        std::wstring st = d.snapshotPending ? tr(S::StatusSaving) : tr(S::StatusSavedSession);
        float w = g.measure(st, Font::Caption);
        Rect sr{rx - w - 20, statusR.y, w + 20, statusR.h};
        g.circle(sr.x + 6, sr.cy(), 3.5f, d.snapshotPending ? yellow : green);
        g.text(st, {sr.x + 16, sr.y, w + 4, sr.h}, Font::Caption, snow3);
        ctx.tooltip(sr, tr(S::TipStatusSaved));
        rx = sr.x - 16;
        if (d.dirtyFile && !d.path.empty()) {
            std::wstring fu = tr(S::StatusFileUnsaved);
            float fw = g.measure(fu, Font::Caption);
            g.text(fu, {rx - fw, statusR.y, fw + 4, statusR.h}, Font::Caption, snow3);
            rx -= fw + 16;
        }
        std::wstring fmtS = fromUtf8(fmt::formatKey(d.format));
        for (auto& ch : fmtS) ch = (wchar_t)towupper(ch);
        if (d.format == fmt::Format::Txt || d.format == fmt::Format::Markdown) fmtS += L" · " + fromUtf8(d.encoding);
        if (!fmtS.empty()) {
            float fw = g.measure(fmtS, Font::Caption);
            g.text(fmtS, {rx - fw, statusR.y, fw + 4, statusR.h}, Font::Caption, snow3);
        }
    }
}

}  // namespace sc
