// Start screen (ADR-0017: opens first; unclosed documents of the last session on top).
#include <windows.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "core/text.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

static std::wstring folderOfPath(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s);
}

static std::wstring localTime(const std::string& iso) {
    SYSTEMTIME st{}, lt{};
    int Y, M, D, h, m, s;
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &s) != 6) return fromUtf8(iso);
    st.wYear = (WORD)Y; st.wMonth = (WORD)M; st.wDay = (WORD)D; st.wHour = (WORD)h; st.wMinute = (WORD)m; st.wSecond = (WORD)s;
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt);
    wchar_t buf[40];
    swprintf(buf, 40, L"%02u.%02u.%04u %02u:%02u", lt.wDay, lt.wMonth, lt.wYear, lt.wHour, lt.wMinute);
    return buf;
}

void App::drawStart(const Rect& area) {
    float colW = std::min(1040.0f, area.w - 64);
    Rect col{std::round(area.x + (area.w - colW) / 2), area.y + 32, colW, area.h - 48};
    float y = col.y;
    gfx.text(tr(S::StartTitle), {col.x, y, col.w, 36}, Font::Title, snow1);
    y += 40;
    gfx.text(tr(S::StartSubtitle), {col.x, y, col.w, 22}, Font::Body, snow2);
    y += 36;

    struct Action { S label; S hint; Icon icon; const wchar_t* keys; int cmd; Color color; bool enabled; };
    Action acts[] = {
        {S::CmdNew, S::HintNew, Icon::Plus, L"Ctrl+N", CmdNewDoc, frost, true},
        {S::SheetNew, S::HintNewSheet, Icon::Grid, L"", CmdNewSheet, green, true},
        {S::CmdOpen, S::HintOpen, Icon::Folder, L"Ctrl+O", CmdOpenFile, blue, true},
        {S::CmdFromTemplate, S::HintTemplate, Icon::Book, L"Ctrl+Alt+N", CmdFromTemplateDlg, purple, true},
    };
    const int nActs = (int)(sizeof(acts) / sizeof(acts[0]));
    float gap = 16, cw = (col.w - (nActs - 1) * gap) / nActs, ch = 90;
    for (int i = 0; i < nActs; ++i) {
        Rect cr{col.x + i * (cw + gap), y, cw, ch};
        card(ctx, cr);
        if (hoverArea(ctx, makeId("start-act", (Id)i + 1), cr, radiusM, night3)) runCommand(acts[i].cmd);
        gfx.strokeRound(cr, radiusM, hairline);
        iconBadge(ctx, {cr.x + 18, cr.y + 18, 40, 40}, acts[i].icon, acts[i].enabled ? acts[i].color : snow3);
        gfx.text(tr(acts[i].label), {cr.x + 72, cr.y + 16, cr.w - 90, 22}, Font::BodyStrong, acts[i].enabled ? snow1 : snow3);
        gfx.text(tr(acts[i].hint), {cr.x + 72, cr.y + 40, cr.w - 90, 20}, Font::Caption, snow3);
        gfx.text(acts[i].keys, {cr.x + 72, cr.y + 62, cr.w - 90, 18}, Font::Tiny, snow3);
    }
    y += ch + 28;

    float leftW = std::round(col.w * 0.6f), rightX = col.x + leftW + 32, rightW = col.w - leftW - 32;
    float ly = y;
    // unclosed documents of the previous session
    if (!unclosed.empty()) {
        sectionLabel(ctx, {col.x, ly, leftW, 18}, tr(S::StartUnclosed));
        ly += 26;
        for (size_t i = 0; i < unclosed.size() && i < 8; ++i) {
            const SessionDoc& s = unclosed[i];
            Rect row{col.x, ly, leftW, 48};
            ly += 52;
            Id id = makeId("unclosed", (Id)i + 1);
            // The close cross sits inside the row. Its click is taken first: the row used to take (and consume)
            // the click before the cross was reached, so the cross opened the document instead of closing it.
            Rect xr{row.r() - 36, row.cy() - 12, 24, 24};
            if (ctx.mouseOver(row) && ctx.clicked(makeId(id, 3), xr, ctx.mouseOver(xr))) {
                std::string sid = s.id;
                later([this, sid] { session.forget(sid); reloadUnclosed(); });
            }
            if (hoverArea(ctx, id, row, radiusM, night2)) { std::string sid = s.id; later([this, sid] { restoreSessionDoc(sid); }); }
            Rect br{row.x + 10, row.cy() - 12, 44, 24};
            gfx.fillRound(br, radiusS, night3);
            std::wstring badge = fromUtf8(s.format.empty() ? std::string("new") : s.format);
            for (auto& c : badge) c = (wchar_t)towupper(c);
            gfx.text(badge, br, Font::Tiny, frost, Align::Center);
            gfx.text(s.title, {row.x + 66, row.y + 6, row.w - 120, 20}, Font::Body, snow1);
            std::wstring sub = localTime(s.updatedAt);
            if (s.dirtyFile) sub += L"   ·   " + std::wstring(tr(S::UnsavedChanges));
            gfx.text(sub, {row.x + 66, row.y + 25, row.w - 120, 18}, Font::Caption, s.dirtyFile ? yellow : snow3);
            if (ctx.mouseOver(row)) iconButton(ctx, makeId(id, 3), xr, Icon::Close, snow3, false, 12);   // drawn; its click is handled above
            if (ctx.mouseOver(row)) ctx.tooltip(xr, tr(S::RemoveFromSession));
        }
        ly += 16;
    }
    sectionLabel(ctx, {col.x, ly, leftW, 18}, tr(S::StartRecent));
    if (!recent_.empty()) {
        std::wstring cl = tr(S::ClearRecent);
        float w = gfx.measure(cl, Font::Caption) + 16;
        Rect cb{col.x + leftW - w, ly - 4, w, 24};
        if (hoverArea(ctx, makeId("recent-clear"), cb, radiusS, night3)) runCommand(CmdClearRecentList);
        gfx.text(cl, cb, Font::Caption, snow3, Align::Center);
    }
    ly += 26;
    float rowH = 46;
    Rect listR{col.x, ly, leftW, std::max(60.0f, col.b() - ly - 28)};
    if (recent_.empty()) {
        gfx.textWrapped(tr(S::StartNoRecent), {listR.x, listR.y + 6, listR.w, 40}, Font::Body, snow3);
    } else {
        ctx.pushClip(listR);
        float off = ctx.scrollBegin(makeId("recent-list"), listR, recent_.size() * (rowH + 4));
        float ry = listR.y - off;
        for (size_t i = 0; i < recent_.size(); ++i) {
            Rect row{listR.x, ry, listR.w, rowH};
            ry += rowH + 4;
            if (row.b() < listR.y || row.y > listR.b()) continue;
            Id id = makeId("recent-row", (Id)i + 1);
            if (hoverArea(ctx, id, row, radiusM, night2)) runCommand(CmdRecentBase + (int)i);
            if (ctx.rightClicked(row)) {
                recentMenuPath_ = (int)i;
                MenuItem a; a.text = tr(S::Open); a.cmd = 1; a.icon = Icon::Folder;
                MenuItem b; b.text = tr(S::RemoveRecent); b.cmd = 2; b.icon = Icon::Close;
                ctx.openMenu(makeId("recent-menu"), ctx.in.mx, ctx.in.my, {a, b});
            }
            std::wstring badge = fromUtf8(recent_[i].format);
            for (auto& c : badge) c = (wchar_t)towupper(c);
            Rect br{row.x + 10, row.cy() - 12, 44, 24};
            gfx.fillRound(br, radiusS, night3);
            gfx.text(badge, br, Font::Tiny, frost, Align::Center);
            gfx.text(fileNameOf(recent_[i].path), {row.x + 66, row.y + 5, row.w - 80, 20}, Font::Body, snow1);
            gfx.text(folderOfPath(recent_[i].path), {row.x + 66, row.y + 24, row.w - 80, 18}, Font::Caption, snow3);
            ctx.tooltip(row, recent_[i].path);
        }
        ctx.scrollEnd();
        ctx.popClip();
    }

    sectionLabel(ctx, {rightX, y, rightW, 18}, tr(S::StartWhat));
    struct Feat { S text; Icon icon; Color color; };
    Feat feats[] = {
        {S::FeatClean, Icon::Sparkle, frost}, {S::FeatPdfEdit, Icon::FileMd, blue}, {S::FeatSheets, Icon::Grid, green},
        {S::FeatLists, Icon::List, blue}, {S::FeatExport, Icon::Upload, green},
        {S::FeatTemplates, Icon::Book, purple}, {S::FeatFacsimile, Icon::Feather, orange}, {S::FeatRecovery, Icon::Shield, yellow},
    };
    float fy = y + 26;
    for (auto& ft : feats) {
        gfx.icon(ft.icon, {rightX, fy + 3, 18, 18}, ft.color);
        float th = gfx.wrappedHeight(tr(ft.text), Font::Body, rightW - 30);
        gfx.textWrapped(tr(ft.text), {rightX + 30, fy + 1, rightW - 30, th + 4}, Font::Body, snow2);
        fy += std::max(30.0f, th + 12);
    }
    std::wstring foot = tr(S::StartDrop);
    if (!lib.portable()) foot = std::wstring(tr(S::DataFallback)) + L" " + lib.dataDir();
    gfx.text(foot, {col.x, col.b() - 18, col.w, 18}, Font::Caption, lib.portable() ? snow3 : yellow);
}

}  // namespace sc
