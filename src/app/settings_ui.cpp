// Settings (ADR-0006, ADR-0015, ADR-0018): general and spelling, the custom theme, Windows integration, data folder.
#include <windows.h>
#include <shellapi.h>

#include <algorithm>

#include "app/app.h"
#include "core/text.h"
#include "editor/fonts.h"
#include "editor/spell.h"
#include "services/integration.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

std::wstring hexOf(uint32_t c) {
    wchar_t b[8];
    swprintf(b, 8, L"%06X", c & 0xFFFFFF);
    return b;
}
bool parseHex(const std::wstring& s, uint32_t& out) {
    std::wstring t = s;
    if (!t.empty() && t[0] == L'#') t.erase(0, 1);
    if (t.size() != 6) return false;
    for (wchar_t ch : t) if (!iswxdigit(ch)) return false;
    out = (uint32_t)wcstoul(t.c_str(), nullptr, 16);
    return true;
}

struct SettingsDialog : Dialog {
    App& app;
    int page = 0;
    // general
    int lang = 0;
    bool spellOn = true, ru = true, en = true, cs = true;
    // theme
    doc::Profile prof;
    std::wstring name, paper, text, heading, link, size;
    int fontIdx = 0;
    std::vector<std::wstring> fontNames;
    std::wstring themeError;
    // integration
    integ::State st;
    bool startMenu = false, desktop = false, contextMenu = false;
    std::vector<bool> assoc;
    std::wstring integMsg;

    explicit SettingsDialog(App& a) : app(a) {
        lang = a.language();
        auto& sp = editor::speller();
        spellOn = sp.enabled;
        ru = sp.langOn[editor::Speller::Ru];
        en = sp.langOn[editor::Speller::En];
        cs = sp.langOn[editor::Speller::Cs];
        loadTheme(a.customProfile());
        for (auto& f : editor::fonts().builtin()) fontNames.push_back(f);
        for (auto& f : editor::fonts().system()) if (std::find(fontNames.begin(), fontNames.end(), f) == fontNames.end()) fontNames.push_back(f);
        std::wstring cur = fromUtf8(prof.styles[(int)doc::StyleId::Normal].font);
        for (size_t i = 0; i < fontNames.size(); ++i) if (fontNames[i] == cur) fontIdx = (int)i;
        loadIntegration();
    }
    void loadTheme(const doc::Profile& p) {
        prof = p;
        name = fromUtf8(p.name);
        paper = hexOf(p.paper);
        text = hexOf(p.text);
        heading = hexOf(p.heading);
        link = hexOf(p.link);
        size = std::to_wstring(p.styles[(int)doc::StyleId::Normal].size / 20);
        int half = p.styles[(int)doc::StyleId::Normal].size % 20;
        if (half) size += L".5";
    }
    void loadIntegration() {
        st = integ::query();
        startMenu = st.startMenu;
        desktop = st.desktop;
        contextMenu = st.contextMenu;
        assoc.clear();
        bool none = st.associated.empty();
        for (auto& e : integ::extensions())
            assoc.push_back(none ? false : std::find(st.associated.begin(), st.associated.end(), e.ext) != st.associated.end());
    }
    float width() const override { return 820; }
    float height(App& a) const override { return std::min(a.gfx.heightDip() - 48, 620.0f); }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::CmdSettings), {r.x + 28, r.y + 20, 300, 28}, Font::Subtitle, snow1);
        // left navigation
        static const S pages[] = {S::SetGeneral, S::SetTheme, S::SetIntegration, S::SetData};
        static const Icon icons[] = {Icon::Sliders, Icon::Sparkle, Icon::Monitor, Icon::Folder};
        float ny = r.y + 68;
        for (int i = 0; i < 4; ++i) {
            Rect row{r.x + 16, ny, 190, 36};
            if (hoverArea(c, makeId("set-nav", (Id)i + 1), row, radiusS, night3, page == i, night3)) page = i;
            g.icon(icons[i], {row.x + 10, row.cy() - 8, 16, 16}, page == i ? look.accent : snow3);
            g.text(tr(pages[i]), {row.x + 34, row.y, row.w - 40, row.h}, Font::Body, page == i ? snow1 : snow2);
            ny += 40;
        }
        Rect body{r.x + 230, r.y + 64, r.w - 230 - 28, r.h - 64 - 76};
        c.pushClip(body);
        switch (page) {
            case 0: general(a, c, body); break;
            case 1: theme(a, c, body); break;
            case 2: integration(a, c, body); break;
            default: data(a, c, body); break;
        }
        c.popClip();
        float by = r.b() - 24 - theme::buttonH;
        float cw = buttonWidth(c, tr(S::Close));
        if (button(c, makeId("set-close"), {r.r() - 28 - cw, by, cw, theme::buttonH}, tr(S::Close), Btn::Primary)) done = true;
    }

    void general(App& a, Ctx& c, const Rect& b) {
        Gfx& g = a.gfx;
        float y = b.y, L = b.x, W = b.w;
        sectionLabel(c, {L, y, W, 18}, tr(S::CmdLanguage));
        y += 24;
        int nl = segmented(c, makeId("set-lang"), {L, y, 260, 32}, {tr(S::LangEnglish), tr(S::LangRussian)}, lang);
        if (nl != lang) { lang = nl; a.setLanguage(lang); }
        y += 52;
        sectionLabel(c, {L, y, W, 18}, tr(S::CmdSpelling));
        y += 26;
        auto& sp = editor::speller();
        if (checkbox(c, makeId("set-spell"), {L, y, W, 22}, spellOn, tr(S::SetSpellOn))) {
            sp.enabled = spellOn;
            a.lib.setKvInt("spell.on", spellOn ? 1 : 0);
        }
        y += 32;
        bool changed = false;
        changed |= checkbox(c, makeId("set-ru"), {L + 24, y, 200, 22}, ru, L"Русский");
        changed |= checkbox(c, makeId("set-en"), {L + 24 + 160, y, 200, 22}, en, L"English");
        changed |= checkbox(c, makeId("set-cs"), {L + 24 + 320, y, 200, 22}, cs, L"Čeština");
        if (changed) {
            sp.setLang(editor::Speller::Ru, ru);
            sp.setLang(editor::Speller::En, en);
            sp.setLang(editor::Speller::Cs, cs);
            std::string v;
            if (ru) v += "ru,";
            if (en) v += "en,";
            if (cs) v += "cs,";
            a.lib.setKv("spell.langs", v.empty() ? "none" : v);
        }
        y += 34;
        std::string words = sp.userWordsText();
        int n = (int)std::count(words.begin(), words.end(), '\n');
        g.text(trf(S::SetUserWords, std::to_wstring(n)), {L, y, W - 180, 30}, Font::Small, snow3);
        if (n > 0) {
            float bw = buttonWidth(c, tr(S::SetClearWords));
            if (button(c, makeId("set-clearwords"), {L + W - bw, y, bw, 30}, tr(S::SetClearWords), Btn::Secondary)) {
                a.lib.setKv("spell.user", "");
                a.showToast(tr(S::SetWordsCleared));
                // takes effect on the next start: Hunspell cannot forget added words at runtime
            }
        }
        y += 44;
        g.textWrapped(tr(S::SetSpellHint), {L, y, W, 60}, Font::Caption, snow3);
    }

    void colorRow(Ctx& c, const Rect& r, const std::wstring& label, std::wstring& hex, const char* key) {
        Gfx& g = c.g;
        g.text(label, {r.x, r.y, 150, r.h}, Font::Body, snow2);
        uint32_t col = 0;
        bool ok = parseHex(hex, col);
        Rect sw{r.x + 160, r.y + 3, r.h - 6, r.h - 6};
        g.fillRound(sw, 6, ok ? rgb(col) : night3);
        g.strokeRound(sw, 6, hairlineStrong);
        FieldOpts fo;
        fo.error = !ok;
        fo.maxLen = 7;
        textField(c, makeId("set-col", makeId(key)), {sw.r() + 10, r.y, 110, r.h}, hex, L"RRGGBB", fo);
    }

    void theme(App& a, Ctx& c, const Rect& b) {
        Gfx& g = a.gfx;
        float y = b.y, L = b.x, W = b.w;
        g.textWrapped(tr(S::SetThemeHint), {L, y, W, 40}, Font::Caption, snow3);
        y += 46;
        g.text(tr(S::SetThemeName), {L, y, 150, 32}, Font::Body, snow2);
        textField(c, makeId("set-tname"), {L + 160, y, 240, 32}, name, L"Nordic");
        y += 42;
        colorRow(c, {L, y, W, 32}, tr(S::SetPaper), paper, "paper");
        y += 40;
        colorRow(c, {L, y, W, 32}, tr(S::SetTextColor), text, "text");
        y += 40;
        colorRow(c, {L, y, W, 32}, tr(S::SetHeadingColor), heading, "heading");
        y += 40;
        colorRow(c, {L, y, W, 32}, tr(S::SetLinkColor), link, "link");
        y += 44;
        g.text(tr(S::SetFont), {L, y, 150, 32}, Font::Body, snow2);
        std::vector<DropItem> items;
        for (auto& f : fontNames) items.push_back({f});
        dropdown(c, makeId("set-font"), {L + 160, y, 240, 32}, items, fontIdx);
        g.text(tr(S::SetSize), {L + 420, y, 80, 32}, Font::Body, snow2);
        FieldOpts so;
        so.maxLen = 4;
        textField(c, makeId("set-size"), {L + 500, y, 70, 32}, size, L"11", so);
        y += 52;
        if (!themeError.empty()) g.text(themeError, {L, y, W, 20}, Font::Caption, red);
        y += 24;
        float aw = buttonWidth(c, tr(S::SetApplyTheme)), rw = buttonWidth(c, tr(S::SetResetTheme));
        if (button(c, makeId("set-apply"), {L, y, aw, theme::buttonH}, tr(S::SetApplyTheme), Btn::Primary)) applyTheme(a);
        if (button(c, makeId("set-reset"), {L + aw + 10, y, rw, theme::buttonH}, tr(S::SetResetTheme), Btn::Secondary)) {
            loadTheme(doc::nordicProfile());
            std::wstring cur = fromUtf8(prof.styles[(int)doc::StyleId::Normal].font);
            for (size_t i = 0; i < fontNames.size(); ++i) if (fontNames[i] == cur) fontIdx = (int)i;
            applyTheme(a);
        }
    }
    void applyTheme(App& a) {
        uint32_t p, t, h, l;
        if (!parseHex(paper, p) || !parseHex(text, t) || !parseHex(heading, h) || !parseHex(link, l)) { themeError = tr(S::SetBadColor); return; }
        double pt = _wtof(size.c_str());
        if (pt < 6 || pt > 48) { themeError = tr(S::SetBadSize); return; }
        themeError.clear();
        doc::Profile np = prof;
        np.name = toUtf8(name.empty() ? L"Nordic" : name);
        np.id = "custom";
        np.builtin = false;
        // headings and quotes follow the new colours when they used the old ones
        for (auto& s : np.styles) {
            if (s.color == (int64_t)prof.heading) s.color = h;
            else if (s.color == (int64_t)prof.text) s.color = -1;
        }
        np.paper = p;
        np.text = t;
        np.heading = h;
        np.link = l;
        np.separator = doc::contrast(p, t) > 3 ? (uint32_t)((((p >> 16 & 0xFF) + (t >> 16 & 0xFF)) / 2) << 16 | (((p >> 8 & 0xFF) + (t >> 8 & 0xFF)) / 2) << 8 | (((p & 0xFF) + (t & 0xFF)) / 2)) : t;
        // body font and size scale every style proportionally
        std::string font = fontIdx >= 0 && fontIdx < (int)fontNames.size() ? toUtf8(fontNames[(size_t)fontIdx]) : prof.styles[0].font;
        int32_t oldBase = prof.styles[(int)doc::StyleId::Normal].size, newBase = (int32_t)(pt * 20 + 0.5);
        std::string oldFont = prof.styles[(int)doc::StyleId::Normal].font;
        for (int i = 0; i < (int)doc::StyleId::Count; ++i) {
            auto& s = np.styles[i];
            if (s.font == oldFont) s.font = font;
            s.size = std::max(120, (int32_t)((int64_t)s.size * newBase / std::max(1, oldBase)));
        }
        a.setCustomProfile(np);
        prof = np;
        a.showToast(tr(S::SetThemeApplied));
    }

    void integration(App& a, Ctx& c, const Rect& b) {
        Gfx& g = a.gfx;
        float y = b.y, L = b.x, W = b.w;
        g.textWrapped(tr(S::SetIntegHint), {L, y, W, 40}, Font::Caption, snow3);
        y += 46;
        if (checkbox(c, makeId("set-start"), {L, y, W, 22}, startMenu, tr(S::SetStartMenu))) {
            integ::setStartMenu(startMenu);
            integMsg = tr(S::SetDone);
        }
        y += 30;
        if (checkbox(c, makeId("set-desk"), {L, y, W, 22}, desktop, tr(S::SetDesktop))) {
            integ::setDesktop(desktop);
            integMsg = tr(S::SetDone);
        }
        y += 30;
        if (checkbox(c, makeId("set-ctx"), {L, y, W, 22}, contextMenu, tr(S::SetContextMenu))) {
            integ::setContextMenu(contextMenu, {}, tr(S::SetOpenInScrolls));
            integMsg = tr(S::SetDone);
        }
        y += 26;
        g.text(tr(S::SetContextHint), {L + 30, y, W - 30, 18}, Font::Tiny, snow3);
        y += 30;
        sectionLabel(c, {L, y, W, 18}, tr(S::SetAssoc));
        y += 26;
        const auto& exts = integ::extensions();
        float colW = W / 4;
        for (size_t i = 0; i < exts.size(); ++i) {
            float x = L + (i % 4) * colW, yy = y + (i / 4) * 28;
            bool v = assoc[i];
            std::wstring label = exts[i].ext;
            if (exts[i].recommended) label += L" •";
            if (checkbox(c, makeId("set-assoc", (Id)i + 1), {x, yy, colW - 8, 22}, v, label)) assoc[i] = v;
        }
        y += ((exts.size() + 3) / 4) * 28 + 6;
        g.text(tr(S::SetAssocHint), {L, y, W, 18}, Font::Tiny, snow3);
        y += 28;
        float x = L;
        auto btn = [&](const char* key, S label, Btn style) {
            float w = buttonWidth(c, tr(label));
            bool hit = button(c, makeId(key), {x, y, w, theme::buttonH}, tr(label), style);
            x += w + 10;
            return hit;
        };
        if (btn("set-assoc-apply", S::SetApplyAssoc, Btn::Primary)) {
            std::vector<std::wstring> on;
            for (size_t i = 0; i < exts.size(); ++i) if (assoc[i]) on.push_back(exts[i].ext);
            integ::setAssociations(on);
            integMsg = tr(S::SetAssocApplied);
        }
        if (btn("set-recommended", S::SetRecommended, Btn::Secondary))
            for (size_t i = 0; i < exts.size(); ++i) assoc[i] = exts[i].recommended;
        if (btn("set-defaults", S::SetDefaultApps, Btn::Secondary)) integ::openDefaultApps();
        y += theme::buttonH + 12;
        x = L;
        if (btn("set-remove", S::SetRemoveAll, Btn::Danger)) {
            integ::removeAll();
            loadIntegration();
            integMsg = tr(S::SetRemoved);
        }
        y += theme::buttonH + 10;
        if (!integMsg.empty()) g.text(integMsg, {L, y, W, 20}, Font::Caption, green);
        y += 24;
        g.textWrapped(tr(S::SetDefaultHint), {L, y, W, 60}, Font::Caption, snow3);
    }

    void data(App& a, Ctx& c, const Rect& b) {
        Gfx& g = a.gfx;
        float y = b.y, L = b.x, W = b.w;
        sectionLabel(c, {L, y, W, 18}, tr(S::SetDataFolder));
        y += 24;
        g.fillRound({L, y, W, 34}, radiusS, night3);
        g.text(a.lib.dataDir(), {L + 12, y, W - 24, 34}, Font::Small, snow2);
        y += 44;
        g.text(tr(a.lib.portable() ? S::SetPortable : S::SetNotPortable), {L, y, W, 20}, Font::Caption, snow3);
        y += 30;
        float bw = buttonWidth(c, tr(S::SetOpenFolder));
        if (button(c, makeId("set-openfolder"), {L, y, bw, theme::buttonH}, tr(S::SetOpenFolder), Btn::Secondary))
            ShellExecuteW(nullptr, L"open", a.lib.dataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        y += theme::buttonH + 20;
        g.textWrapped(tr(S::SetDataHint), {L, y, W, 80}, Font::Caption, snow3);
    }
};

}  // namespace

std::unique_ptr<Dialog> makeSettingsDialog(App& a) { return std::make_unique<SettingsDialog>(a); }

void App::setCustomProfile(const doc::Profile& p) {
    custom_ = p;
    lib.setKv("profile.custom", json::write(doc::profileToJson(p)));
    for (auto& d : docs_) if (d->doc.profile == doc::ProfileMode::Custom) applyProfile(*d);
    ctx.repaint = true;
}

}  // namespace sc
