// Templates (ADR-0011): save the current document as a template, the library with groups, tags and search,
// a new document from a template, and explicit editing of the template itself.
#include <windows.h>

#include <algorithm>

#include "app/app.h"
#include "core/text.h"

namespace sc {

using namespace ui;
using namespace ui::theme;

namespace {

std::wstring trimmed(std::wstring s) {
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.erase(0, 1);
    return s;
}

std::wstring lowerW(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

std::vector<std::wstring> splitTags(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t p = 0;
    while (p <= s.size()) {
        size_t e = s.find_first_of(L",;", p);
        if (e == std::wstring::npos) e = s.size();
        std::wstring t = trimmed(s.substr(p, e - p));
        if (!t.empty() && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
        p = e + 1;
    }
    return out;
}

std::wstring titleWithoutExt(const std::wstring& t) {
    size_t dot = t.find_last_of(L'.');
    return dot != std::wstring::npos && dot > 0 ? t.substr(0, dot) : t;
}

Color colorOf(uint32_t c) { return rgb(c); }

// ---------------------------------------------------------------- save as template

struct SaveTemplateDialog : Dialog {
    App& app;
    OpenDoc& d;
    std::wstring name, group, tags, description, error;
    bool keepMeta = false;
    std::vector<TemplateGroup> groups;
    std::vector<TemplateTag> allTags;

    SaveTemplateDialog(App& a, OpenDoc& doc) : app(a), d(doc) {
        name = titleWithoutExt(d.title);
        groups = app.lib.templateGroups();
        allTags = app.lib.templateTags();
    }
    float width() const override { return 600; }
    float height(App&) const override { return 560; }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        float L = r.x + 28, W = r.w - 56, y = r.y + 20;
        g.text(tr(S::TplSaveTitle), {L, y, W, 28}, Font::Subtitle, snow1);
        y += 34;
        g.textWrapped(tr(S::TplSaveHint), {L, y, W, 36}, Font::Caption, snow3);
        y += 40;
        sectionLabel(c, {L, y, W, 18}, tr(S::TplName));
        y += 22;
        textField(c, makeId("tpl-name"), {L, y, W, 32}, name, L"");
        y += 44;
        sectionLabel(c, {L, y, W, 18}, tr(S::TplGroup));
        y += 22;
        textField(c, makeId("tpl-group"), {L, y, W, 32}, group, tr(S::TplNoGroup));
        y += 38;
        {
            float x = L;
            for (size_t i = 0; i < groups.size() && i < 12; ++i) {
                float w = chipWidth(c, groups[i].name, Icon::Folder);
                if (x + w > L + W) break;
                if (chip(c, makeId("tpl-gchip", (Id)i + 1), {x, y, w, 26}, groups[i].name, Color{0, 0, 0, 0}, Icon::Folder, false, group == groups[i].name) == 1)
                    group = groups[i].name;
                x += w + 6;
            }
            if (!groups.empty()) y += 34;
        }
        sectionLabel(c, {L, y, W, 18}, tr(S::TplTags));
        y += 22;
        textField(c, makeId("tpl-tags"), {L, y, W, 32}, tags, tr(S::TplTagsHint));
        y += 38;
        {
            auto cur = splitTags(tags);
            float x = L;
            for (size_t i = 0; i < allTags.size() && i < 16; ++i) {
                float w = chipWidth(c, allTags[i].name);
                if (x + w > L + W) break;
                bool on = std::find(cur.begin(), cur.end(), allTags[i].name) != cur.end();
                if (chip(c, makeId("tpl-tchip", (Id)i + 1), {x, y, w, 26}, allTags[i].name, colorOf(allTags[i].color), Icon::None, false, on) == 1) {
                    if (on) cur.erase(std::find(cur.begin(), cur.end(), allTags[i].name));
                    else cur.push_back(allTags[i].name);
                    tags.clear();
                    for (auto& t : cur) { if (!tags.empty()) tags += L", "; tags += t; }
                }
                x += w + 6;
            }
            if (!allTags.empty()) y += 34;
        }
        sectionLabel(c, {L, y, W, 18}, tr(S::TplDescription));
        y += 22;
        textField(c, makeId("tpl-desc"), {L, y, W, 32}, description, L"");
        y += 44;
        checkbox(c, makeId("tpl-meta"), {L, y, W, 22}, keepMeta, tr(S::TplKeepMeta));
        float by = r.b() - 24 - theme::buttonH;
        if (!error.empty()) g.text(error, {L, by - 30, W, 22}, Font::Caption, red);
        float sw = buttonWidth(c, tr(S::TplSaveBtn)), cw = buttonWidth(c, tr(S::Cancel));
        if (button(c, makeId("tpl-cancel"), {r.r() - 28 - sw - 10 - cw, by, cw, theme::buttonH}, tr(S::Cancel), Btn::Secondary)) done = true;
        if (button(c, makeId("tpl-save"), {r.r() - 28 - sw, by, sw, theme::buttonH}, tr(S::TplSaveBtn), Btn::Primary) || c.consumeKey(VK_RETURN)) save(a);
    }
    void save(App& a) {
        std::wstring n = trimmed(name);
        if (n.empty()) { error = tr(S::TplNameRequired); return; }
        TemplateInfo t;
        t.name = n;
        t.groupId = a.lib.ensureGroup(group);
        if (a.lib.templateNameTaken(n, t.groupId, "")) { error = tr(S::TplNameTaken); return; }
        t.description = trimmed(description);
        for (auto& tag : splitTags(tags)) t.tagIds.push_back(a.lib.ensureTag(tag));
        doc::Document snap = d.doc;
        if (!keepMeta) snap.meta = doc::Meta{};   // ADR-0010: nothing is carried over unless asked
        if (!a.lib.saveTemplate(t, fmt::exportScroll(snap))) { error = tr(S::SaveFailed); return; }
        a.showToast(trf(S::TplSaved, n));
        done = true;
    }
};

// ---------------------------------------------------------------- library

struct TemplatesDialog : Dialog {
    App& app;
    std::vector<TemplateInfo> list;
    std::vector<TemplateGroup> groups;
    std::vector<TemplateTag> tags;
    std::wstring search;
    std::string groupFilter = "*";   // "*" all, "" no group, "fav" favourites, otherwise group id
    std::vector<std::string> tagFilter;
    std::string selected;
    bool confirmDelete = false;

    explicit TemplatesDialog(App& a) : app(a) { reload(); }
    void reload() {
        list = app.lib.templates();
        groups = app.lib.templateGroups();
        tags = app.lib.templateTags();
        if (!selected.empty() && std::none_of(list.begin(), list.end(), [&](auto& t) { return t.id == selected; })) selected.clear();
    }
    const TemplateTag* tagById(const std::string& id) const {
        for (auto& t : tags) if (t.id == id) return &t;
        return nullptr;
    }
    std::wstring groupName(const std::string& id) const {
        for (auto& g : groups) if (g.id == id) return g.name;
        return tr(S::TplNoGroup);
    }
    bool visible(const TemplateInfo& t) const {
        if (groupFilter == "fav" && !t.favorite) return false;
        if (groupFilter != "*" && groupFilter != "fav" && t.groupId != groupFilter) return false;
        for (auto& tf : tagFilter) if (std::find(t.tagIds.begin(), t.tagIds.end(), tf) == t.tagIds.end()) return false;
        if (!search.empty()) {
            std::wstring q = lowerW(search);
            std::wstring hay = lowerW(t.name + L" " + t.description + L" " + groupName(t.groupId));
            for (auto& tg : t.tagIds) if (auto* p = tagById(tg)) hay += L" " + lowerW(p->name);
            if (hay.find(q) == std::wstring::npos) return false;
        }
        return true;
    }
    float width() const override { return 900; }
    float height(App& a) const override { return std::min(a.gfx.heightDip() - 48, 640.0f); }
    void draw(App& a, Ctx& c, const Rect& r) override {
        Gfx& g = a.gfx;
        g.text(tr(S::TplLibraryTitle), {r.x + 28, r.y + 20, 300, 28}, Font::Subtitle, snow1);
        FieldOpts so;
        so.icon = Icon::Search;
        textField(c, makeId("tpl-search"), {r.r() - 28 - 300, r.y + 18, 300, 32}, search, tr(S::TplSearch), so);
        // left: groups
        Rect side{r.x + 16, r.y + 64, 210, r.h - 64 - 76};
        float y = side.y;
        auto groupRow = [&](const std::string& key, const std::wstring& label, int count, Icon icon) {
            Rect row{side.x, y, side.w, 34};
            bool sel = groupFilter == key;
            if (hoverArea(c, makeId("tpl-grp", makeId(fromUtf8(key))), row, radiusS, night3, sel, night3)) { groupFilter = key; }
            g.icon(icon, {row.x + 10, row.cy() - 8, 16, 16}, sel ? look.accent : snow3);
            g.text(label, {row.x + 34, row.y, row.w - 74, row.h}, Font::Body, sel ? snow1 : snow2);
            g.text(std::to_wstring(count), {row.r() - 44, row.y, 34, row.h}, Font::Caption, snow3, Align::Right);
            y += 36;
        };
        int fav = 0, nogroup = 0;
        for (auto& t : list) { fav += t.favorite; nogroup += t.groupId.empty(); }
        groupRow("*", tr(S::TplAll), (int)list.size(), Icon::Book);
        groupRow("fav", tr(S::TplFavorites), fav, Icon::Star);
        y += 6;
        for (auto& gr : groups) groupRow(gr.id, gr.name, gr.count, Icon::Folder);
        if (nogroup) groupRow("", tr(S::TplNoGroup), nogroup, Icon::Folder);
        // tag filter chips
        Rect main{side.r() + 16, r.y + 64, r.r() - 28 - side.r() - 16, r.h - 64 - 76};
        float my = main.y;
        if (!tags.empty()) {
            float x = main.x;
            for (size_t i = 0; i < tags.size(); ++i) {
                float w = chipWidth(c, tags[i].name);
                if (x + w > main.r()) break;
                bool on = std::find(tagFilter.begin(), tagFilter.end(), tags[i].id) != tagFilter.end();
                if (chip(c, makeId("tpl-filter", (Id)i + 1), {x, my, w, 26}, tags[i].name, colorOf(tags[i].color), Icon::None, false, on) == 1) {
                    if (on) tagFilter.erase(std::find(tagFilter.begin(), tagFilter.end(), tags[i].id));
                    else tagFilter.push_back(tags[i].id);
                }
                x += w + 6;
            }
            my += 36;
        }
        // cards
        std::vector<const TemplateInfo*> shown;
        for (auto& t : list) if (visible(t)) shown.push_back(&t);
        Rect area{main.x, my, main.w, main.b() - my};
        if (list.empty()) {
            g.textWrapped(tr(S::TplEmpty), {area.x, area.y + 20, area.w, 60}, Font::Body, snow3);
        } else if (shown.empty()) {
            g.text(tr(S::TplNothingFound), {area.x, area.y + 20, area.w, 24}, Font::Body, snow3);
        }
        float rowH = 70;
        c.pushClip(area);
        float off = c.scrollBegin(makeId("tpl-scroll"), area, shown.size() * (rowH + 8));
        float cy = area.y - off;
        for (auto* t : shown) {
            Rect cr{area.x, cy, area.w - 12, rowH};
            cy += rowH + 8;
            if (cr.b() < area.y || cr.y > area.b()) continue;
            bool sel = t->id == selected;
            Id cid = makeId("tpl-card", makeId(fromUtf8(t->id)));
            card(c, cr, sel ? night3 : night2);
            // the star sits on the card: its click is taken before the card's, which consumed it
            Rect star{cr.r() - 40, cr.y + 10, 28, 28};
            Id starId = makeId("tpl-star", makeId(fromUtf8(t->id)));
            bool starHit = c.clicked(starId, star, c.mouseOver(star));
            bool clicked = hoverArea(c, cid, cr, radiusM, night3, sel, night3);
            if (sel) g.strokeRound(cr, radiusM, look.accent.withAlpha(0.6f));
            else g.strokeRound(cr, radiusM, hairline);
            if (clicked) {
                if (sel && c.in.dbl) { create(a, t->id); return; }
                selected = t->id;
                confirmDelete = false;
            }
            iconButton(c, starId, star, Icon::Star, t->favorite ? yellow : snow3, t->favorite, 16);
            if (starHit) {
                app.lib.setTemplateFavorite(t->id, !t->favorite);
                std::string keep = t->id;
                reload();
                selected = keep;
                c.popClip();
                c.scrollEnd();
                return;
            }
            g.text(t->name, {cr.x + 16, cr.y + 10, cr.w - 70, 22}, Font::BodyStrong, snow1);
            std::wstring sub = groupName(t->groupId);
            if (!t->description.empty()) sub += L"  ·  " + t->description;
            g.text(sub, {cr.x + 16, cr.y + 34, cr.w * 0.55f, 20}, Font::Caption, snow3);
            float tx = cr.x + 16 + cr.w * 0.55f + 10;
            for (auto& tg : t->tagIds) {
                const TemplateTag* p = tagById(tg);
                if (!p) continue;
                float w = chipWidth(c, p->name);
                if (tx + w > cr.r() - 50) break;
                chip(c, makeId("tpl-ctag", makeId(fromUtf8(t->id + tg))), {tx, cr.y + 32, w, 24}, p->name, colorOf(p->color));
                tx += w + 4;
            }
            std::wstring used = trf(S::TplUsed, std::to_wstring(t->useCount));
            g.text(used, {cr.r() - 200, cr.y + 10, 150, 20}, Font::Tiny, snow3, Align::Right);
        }
        c.scrollEnd();
        c.popClip();
        // footer
        float by = r.b() - 24 - theme::buttonH;
        float x = r.x + 28;
        bool has = !selected.empty();
        if (has) {
            float ew = buttonWidth(c, tr(S::TplEdit));
            if (button(c, makeId("tpl-edit"), {x, by, ew, theme::buttonH}, tr(S::TplEdit), Btn::Secondary)) {
                std::string id = selected;
                done = true;
                a.later([&a, id] { a.editTemplate(id); });
                return;
            }
            x += ew + 10;
            std::wstring dl = confirmDelete ? tr(S::TplDeleteConfirm) : tr(S::TplDelete);
            float dw = buttonWidth(c, dl);
            if (button(c, makeId("tpl-del"), {x, by, dw, theme::buttonH}, dl, Btn::Danger)) {
                if (!confirmDelete) confirmDelete = true;
                else {
                    app.lib.deleteTemplate(selected);
                    selected.clear();
                    confirmDelete = false;
                    reload();
                }
            }
        }
        float nw = buttonWidth(c, tr(S::TplCreate)), cw = buttonWidth(c, tr(S::Close));
        if (button(c, makeId("tpl-close"), {r.r() - 28 - nw - 10 - cw, by, cw, theme::buttonH}, tr(S::Close), Btn::Secondary)) done = true;
        if (button(c, makeId("tpl-create"), {r.r() - 28 - nw, by, nw, theme::buttonH}, tr(S::TplCreate), Btn::Primary, Icon::None, has) ||
            (has && c.consumeKey(VK_RETURN)))
            create(a, selected);
    }
    void create(App& a, const std::string& id) {
        done = true;
        a.later([&a, id] { a.newFromTemplate(id); });
    }
};

}  // namespace

std::unique_ptr<Dialog> makeSaveTemplateDialog(App& a, OpenDoc& d) { return std::make_unique<SaveTemplateDialog>(a, d); }
std::unique_ptr<Dialog> makeTemplatesDialog(App& a) { return std::make_unique<TemplatesDialog>(a); }

void App::newFromTemplate(const std::string& id) {
    Bytes snap;
    if (!lib.templateSnapshot(id, snap)) { showToast(tr(S::OpenFailed), true); return; }
    fmt::ImportResult r = fmt::importScroll(snap);
    if (!r.ok) { showToast(tr(S::OpenFailed), true); return; }
    std::wstring name;
    for (auto& t : lib.templates()) if (t.id == id) name = t.name;
    lib.markTemplateUsed(id);
    // a copy: the template itself never changes from here (ADR-0011); fields stay as {Name} until export
    OpenDoc* d = newDocument(std::move(r.doc), trf(S::TplCopyTitle, name));
    d->format = fmt::Format::Docx;
    d->dirtyFile = true;
}

void App::editTemplate(const std::string& id) {
    for (size_t i = 0; i < docs_.size(); ++i)
        if (docs_[i]->templateId == id) { activate((int)i); return; }
    Bytes snap;
    if (!lib.templateSnapshot(id, snap)) { showToast(tr(S::OpenFailed), true); return; }
    fmt::ImportResult r = fmt::importScroll(snap);
    if (!r.ok) { showToast(tr(S::OpenFailed), true); return; }
    std::wstring name;
    for (auto& t : lib.templates()) if (t.id == id) name = t.name;
    OpenDoc* d = newDocument(std::move(r.doc), name);
    d->templateId = id;
    d->format = fmt::Format::Scroll;
    d->dirtyFile = false;
    session.snapshot(d->id, d->doc, infoOf(*d));
}

bool App::saveTemplateDoc(OpenDoc& d) {
    if (!lib.updateTemplateSnapshot(d.templateId, fmt::exportScroll(d.doc))) { showToast(tr(S::SaveFailed), true); return false; }
    d.dirtyFile = false;
    d.snapshotPending = true;
    showToast(trf(S::TplSaved, d.title));
    return true;
}

}  // namespace sc
