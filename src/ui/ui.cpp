#include <cstdio>
#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <imm.h>
#include <cwctype>

#include "core/i18n.h"
#include "core/text.h"

extern FILE* g_dbg;

namespace sc::ui {

using namespace theme;

Look look;

Id makeId(std::wstring_view s, Id seed) {
    Id h = seed ? seed : 1469598103934665603ULL;
    for (wchar_t ch : s) { h ^= (Id)ch; h *= 1099511628211ULL; }
    return h;
}

Id makeId(int64_t v, Id seed) {
    Id h = seed ? seed : 1469598103934665603ULL;
    for (int i = 0; i < 8; ++i) { h ^= (Id)((v >> (8 * i)) & 0xFF); h *= 1099511628211ULL; }
    return h;
}

// ---------------------------------------------------------------- context

void Ctx::beginFrame(double now) {
    dt = std::clamp(now - time, 0.0, 0.05);
    if (time == 0) dt = 0.016;
    time = now;
    topLayerPrev = topLayer;
    if (popupKind_ != PopupKind::None) topLayerPrev = std::max(topLayerPrev, 30);
    topLayer = 0;
    layer = 0;
    repaint = false;
    wantsCaret = false;
    textFocused = false;
    cursor = Cursor::Arrow;
    focusables.clear();
    captionExclusions.clear();
    clips_.clear();
    blockersPrev_.swap(blockers_);
    blockers_.clear();
    if (drag.armed && !drag.started && in.down) {
        float dx = in.mx - drag.startX, dy = in.my - drag.startY;
        if (dx * dx + dy * dy > 16) { drag.started = true; drag.copy = in.ctrl; }
    }
    if (drag.started) { drag.copy = in.ctrl; repaint = true; }
    if (drag.started && in.released) drag.dropped = true;
    if (drag.armed && !drag.started && !in.down) drag = Drag{};
    if (drag.started && std::find(in.keys.begin(), in.keys.end(), (unsigned)VK_ESCAPE) != in.keys.end()) {
        drag = Drag{};
        consumeKey(VK_ESCAPE);
    }
    tipPending_.clear();
}

void Ctx::endFrame() {
    // Tab cycles text fields
    bool tab = false, back = false;
    for (unsigned k : in.keys) if (k == VK_TAB) { tab = true; back = in.shift; }
    if (tab && !focusables.empty()) {
        auto it = std::find(focusables.begin(), focusables.end(), focus);
        size_t i = it == focusables.end() ? 0 : (size_t)(it - focusables.begin());
        if (it != focusables.end()) i = back ? (i + focusables.size() - 1) % focusables.size() : (i + 1) % focusables.size();
        pendingFocus = focusables[i];
        repaint = true;
    }
    if (focus && std::find(focusables.begin(), focusables.end(), focus) == focusables.end()) focus = 0;
    if (!in.down) active = 0;
    if (drag.dropped || (drag.started && !in.down)) drag = Drag{};
    // tooltip: same target for 0.5 s
    if (tipPending_.empty() || popupOpen() || in.down) { tipText_.clear(); tipSince_ = time; tipRect_ = {}; }
    else if (tipPending_ != tipText_ || tipPendingRect_.x != tipRect_.x || tipPendingRect_.y != tipRect_.y) {
        tipText_ = tipPending_;
        tipRect_ = tipPendingRect_;
        tipSince_ = time;
        repaint = true;
    } else if (time - tipSince_ < 0.55) repaint = true;
    in.clearFrame();
}

void Ctx::tooltip(const Rect& r, const std::wstring& text) {
    if (text.empty() || drag.started) return;
    if (mouseOver(r)) { tipPending_ = text; tipPendingRect_ = r; }
}

void Ctx::drawTooltip() {
    if (tipText_.empty() || time - tipSince_ < 0.55) return;
    float W = g.widthDip(), H = g.heightDip();
    float tw = std::min(360.0f, g.measure(tipText_, Font::Caption) + 2);
    float th = g.wrappedHeight(tipText_, Font::Caption, tw);
    Rect b{tipRect_.x, tipRect_.b() + 6, tw + 20, th + 12};
    if (b.r() > W - 8) b.x = W - 8 - b.w;
    if (b.b() > H - 8) b.y = tipRect_.y - b.h - 6;
    if (b.x < 8) b.x = 8;
    g.fillRound(b, 8, night4);
    g.strokeRound(b, 8, hairlineStrong);
    g.textWrapped(tipText_, {b.x + 10, b.y + 6, tw, th}, Font::Caption, snow1);
}

bool Ctx::dragSource(Id id, const Rect& r, int kind, int64_t payload, bool over, int64_t payload2) {
    if (over && in.pressed && !drag.armed && !drag.started) {
        drag = Drag{};
        drag.src = id;
        drag.kind = kind;
        drag.payload = payload;
        drag.payload2 = payload2;
        drag.srcRect = r;
        drag.grabDX = in.downX - r.x;
        drag.grabDY = in.downY - r.y;
        drag.startX = in.downX;
        drag.startY = in.downY;
        drag.armed = true;
    }
    return drag.started && drag.src == id;
}

bool Ctx::mouseOver(const Rect& r) const {
    if (!interactive()) return false;
    if (!r.contains(in.mx, in.my)) return false;
    for (auto& c : clips_) if (!c.contains(in.mx, in.my)) return false;
    for (auto& b : blockersPrev_) if (b.layer > layer && b.r.contains(in.mx, in.my)) return false;
    return true;
}

float Ctx::anim(Id id, float target, float speed) {
    auto it = anims_.find(id);
    if (it == anims_.end()) { anims_[id] = target; return target; }
    float& v = it->second;
    float k = 1.0f - std::exp(-speed * (float)dt);
    v += (target - v) * k;
    if (std::fabs(target - v) < 0.002f) v = target;
    else repaint = true;
    return v;
}

bool Ctx::key(unsigned vk) const { return std::find(in.keys.begin(), in.keys.end(), vk) != in.keys.end(); }

bool Ctx::consumeKey(unsigned vk) {
    auto it = std::find(in.keys.begin(), in.keys.end(), vk);
    if (it == in.keys.end()) return false;
    in.keys.erase(it);
    return true;
}

void Ctx::pushClip(const Rect& r) { clips_.push_back(r); g.pushClip(r); }
void Ctx::popClip() { if (!clips_.empty()) clips_.pop_back(); g.popClip(); }

float Ctx::scrollBegin(Id id, const Rect& view, float contentH) {
    float maxOff = std::max(0.0f, contentH - view.h);
    float& tgt = scrollTarget_[id];
    tgt = std::clamp(tgt, 0.0f, maxOff);
    float& cur = scroll_[id];
    float k = 1.0f - std::exp(-22.0f * (float)dt);
    cur += (tgt - cur) * k;
    if (std::fabs(tgt - cur) < 0.3f) cur = tgt; else repaint = true;
    cur = std::clamp(cur, 0.0f, maxOff);
    scrollStack_.push_back({id, view, contentH});
    pushClip(view);
    return std::round(cur * g.scale()) / g.scale();
}

void Ctx::scrollEnd() {
    if (scrollStack_.empty()) return;
    ScrollFrame f = scrollStack_.back();
    scrollStack_.pop_back();
    popClip();
    float maxOff = std::max(0.0f, f.contentH - f.view.h);
    bool over = mouseOver(f.view);
    if (::g_dbg && in.wheel != 0) {
        fprintf(::g_dbg, "scrollEnd wheel=%.0f over=%d max=%.0f layer=%d topPrev=%d mx=%.0f my=%.0f view=%.0f,%.0f,%.0f,%.0f clips=%zu\n", in.wheel, (int)over, maxOff,
                layer, topLayerPrev, in.mx, in.my, f.view.x, f.view.y, f.view.w, f.view.h, clips_.size());
        fflush(::g_dbg);
    }
    if (over && in.wheel != 0 && maxOff > 0) {
        scrollTarget_[f.id] = std::clamp(scrollTarget_[f.id] - in.wheel / 120.0f * 72.0f, 0.0f, maxOff);
        in.wheel = 0;
        repaint = true;
    }
    if (maxOff > 0) {
        float vis = anim(makeId(f.id, 77), over ? 1.0f : 0.0f, 10);
        if (vis > 0.01f) {
            float trackH = f.view.h - 8;
            float thumbH = std::max(28.0f, trackH * f.view.h / f.contentH);
            float t = scroll_[f.id] / maxOff;
            Rect thumb{f.view.r() - 6, f.view.y + 4 + (trackH - thumbH) * t, 3, thumbH};
            g.fillRound(thumb, 1.5f, snow3.withAlpha(0.5f * vis));
        }
    }
}

// ---------------------------------------------------------------- popups

void Ctx::openList(Id owner, const Rect& anchor, const std::vector<DropItem>& items, int sel, float width) {
    popupKind_ = PopupKind::List;
    popupOwner_ = owner;
    popupAnchor_ = anchor;
    popupItems_ = items;
    popupSel_ = sel;
    // a list is never narrower than its longest item, so short fields (font size) still show every value
    float need = 0;
    for (auto& it : items) need = std::max(need, g.measure(it.text, Font::Body) + (it.hint.empty() ? 0 : g.measure(it.hint, Font::Caption) + 16));
    popupWidth_ = std::max(width > 0 ? width : anchor.w, need + 64);
    popupOpenedAt_ = time;
    snap(makeId("popup-fade", 0), 0);
    repaint = true;
}

void Ctx::openCalendar(Id owner, const Rect& anchor, Date d, int fdow) {
    popupKind_ = PopupKind::Calendar;
    popupOwner_ = owner;
    popupAnchor_ = anchor;
    popupDate_ = d;
    Date base = d.set() ? d : Date::today();
    popupMonth_ = {base.y, base.m, 1};
    popupFdow_ = fdow;
    popupOpenedAt_ = time;
    snap(makeId("popup-fade", 0), 0);
    repaint = true;
}

bool Ctx::takeListResult(Id owner, int& sel) {
    if (resultOwner_ != owner || listResult_ < 0) return false;
    sel = listResult_;
    listResult_ = -1;
    resultOwner_ = 0;
    return true;
}

bool Ctx::takeDateResult(Id owner, Date& d) {
    if (resultOwner_ != owner || !dateResult_) return false;
    d = dateValue_;
    dateResult_ = false;
    resultOwner_ = 0;
    return true;
}

void Ctx::openMenu(Id owner, float x, float y, std::vector<MenuItem> items) {
    popupKind_ = PopupKind::Menu;
    popupOwner_ = owner;
    popupAnchor_ = {x, y, 0, 0};
    menuItems_ = std::move(items);
    menuOpenSub_ = -1;
    popupOpenedAt_ = time;
    snap(makeId("popup-fade", 0), 0);
    repaint = true;
}

void Ctx::openMulti(Id owner, const Rect& anchor, std::vector<DropItem> items, bool allowCreate, float width) {
    popupKind_ = PopupKind::Multi;
    popupOwner_ = owner;
    popupAnchor_ = anchor;
    popupItems_ = std::move(items);
    popupWidth_ = width > 0 ? width : std::max(anchor.w, 260.0f);
    multiCreate_ = allowCreate;
    multiSearch_.clear();
    popupOpenedAt_ = time;
    snap(makeId("popup-fade", 0), 0);
    pendingFocus = makeId("multi-search", 0);
    repaint = true;
}

void Ctx::updateMultiItems(Id owner, std::vector<DropItem> items) {
    if (popupKind_ == PopupKind::Multi && popupOwner_ == owner) popupItems_ = std::move(items);
}

bool Ctx::takeMenuResult(Id owner, int& cmd) {
    if (resultOwner_ != owner || menuResult_ == 0) return false;
    cmd = menuResult_;
    menuResult_ = 0;
    resultOwner_ = 0;
    return true;
}

bool Ctx::takeMultiToggle(Id owner, int& index) {
    if (resultOwner_ != owner || multiToggle_ < 0) return false;
    index = multiToggle_;
    multiToggle_ = -1;
    return true;
}

bool Ctx::takeMultiCreate(Id owner, std::wstring& text) {
    if (resultOwner_ != owner || !multiCreated_) return false;
    text = multiCreateText_;
    multiCreated_ = false;
    return true;
}

static float menuWidth(Gfx& g, const std::vector<MenuItem>& items) {
    float w = 180;
    for (auto& m : items) {
        if (m.separator) continue;
        float x = g.measure(m.text, Font::Body) + 92 + (m.hint.empty() ? 0 : g.measure(m.hint, Font::Caption) + 24);
        w = std::max(w, x);
    }
    return std::min(w, 440.0f);
}
static float menuHeight(const std::vector<MenuItem>& items) {
    float h = 12;
    for (auto& m : items) h += m.separator ? 9 : 32;
    return h;
}

void Ctx::drawPopups() {
    if (popupKind_ == PopupKind::None) return;
    setLayer(30);   // above dialogs (20) and the search overlay (18)
    float fade = anim(makeId("popup-fade", 0), 1.0f, 26);
    float W = g.widthDip(), H = g.heightDip();
    if (popupKind_ == PopupKind::Menu) {
        float mw = menuWidth(g, menuItems_), mh = menuHeight(menuItems_);
        Rect mb{popupAnchor_.x, popupAnchor_.y, mw, mh};
        if (mb.r() > W - 8) mb.x = W - 8 - mw;
        if (mb.b() > H - 8) mb.y = std::max(8.0f, H - 8 - mh);
        Rect sb{};
        bool haveSub = menuOpenSub_ >= 0 && menuOpenSub_ < (int)menuItems_.size() && !menuItems_[menuOpenSub_].sub.empty();
        if (haveSub) {
            float yy = mb.y + 6;
            for (int i = 0; i < menuOpenSub_; ++i) yy += menuItems_[i].separator ? 9 : 32;
            auto& sub = menuItems_[menuOpenSub_].sub;
            sb = {mb.r() - 4, yy - 6, menuWidth(g, sub), menuHeight(sub)};
            if (sb.r() > W - 8) sb.x = mb.x - sb.w + 4;
            if (sb.b() > H - 8) sb.y = std::max(8.0f, H - 8 - sb.h);
        }
        bool inside = mb.contains(in.mx, in.my) || (haveSub && sb.contains(in.mx, in.my));
        if (((in.pressed || in.rpressed) && !inside && (time - popupOpenedAt_) > 0.05) || key(VK_ESCAPE)) {
            consumeKey(VK_ESCAPE);
            popupKind_ = PopupKind::None;
            consumeMouse();
            in.rpressed = false;
            repaint = true;
            return;
        }
        auto drawList = [&](const Rect& box, std::vector<MenuItem>& items, bool isSub) {
            g.shadow(box, 10, 8, 0.22f);
            g.fillRound(box, 10, night4);
            g.strokeRound(box, 10, hairlineStrong);
            float y = box.y + 6;
            for (int i = 0; i < (int)items.size(); ++i) {
                MenuItem& m = items[i];
                if (m.separator) { g.line(box.x + 10, y + 4.5f, box.r() - 10, y + 4.5f, hairline); y += 9; continue; }
                Rect row{box.x + 6, y, box.w - 12, 32};
                bool over = row.contains(in.mx, in.my) && !m.disabled;
                if (over && !isSub) menuOpenSub_ = m.sub.empty() ? -1 : i;
                bool hl = over || (!isSub && i == menuOpenSub_);
                if (hl) g.fillRound(row, 7, night3);
                float x = row.x + 10;
                Color fg = m.disabled ? snow3 : (m.color.a > 0 && m.icon == Icon::None ? snow1 : snow1);
                if (m.icon != Icon::None) g.icon(m.icon, {x, row.cy() - 8, 16, 16}, m.color.a > 0 ? m.color : snow2);
                else if (m.color.a > 0) g.circle(x + 6, row.cy(), 4.5f, m.color);
                x += 26;
                g.text(m.text, {x, row.y, row.r() - x - 30, row.h}, Font::Body, fg);
                if (!m.hint.empty()) g.text(m.hint, {row.r() - 140, row.y, 130, row.h}, Font::Caption, snow3, Align::Right);
                if (m.checked) g.icon(Icon::Check, {row.r() - 24, row.cy() - 8, 16, 16}, look.accent);
                if (!m.sub.empty()) g.icon(Icon::ChevRight, {row.r() - 22, row.cy() - 7, 14, 14}, snow3);
                if (over && in.released && m.sub.empty() && (time - popupOpenedAt_) > 0.1) {
                    resultOwner_ = popupOwner_;
                    menuResult_ = m.cmd;
                    popupKind_ = PopupKind::None;
                    consumeMouse();
                    repaint = true;
                    return true;
                }
                y += 32;
            }
            return false;
        };
        // Hovering the main list changes menuOpenSub_ (to -1 over an item without a submenu): the submenu
        // drawn this frame is the one measured above. Indexing with the new value read menuItems_[-1] and
        // crashed when the mouse went down the File menu past "Recent" onto a plain item.
        int subIdx = menuOpenSub_;
        g.pushOpacity(fade);
        bool done = drawList(mb, menuItems_, false);
        if (menuOpenSub_ != subIdx) repaint = true;
        if (!done && haveSub && popupKind_ == PopupKind::Menu && menuOpenSub_ == subIdx)
            drawList(sb, menuItems_[(size_t)subIdx].sub, true);
        g.popOpacity();
        if (in.released) consumeMouse();
        return;
    }
    if (popupKind_ == PopupKind::Multi) {
        std::vector<int> vis;
        for (int i = 0; i < (int)popupItems_.size(); ++i)
            if (multiSearch_.empty() || containsCI(popupItems_[i].text, multiSearch_)) vis.push_back(i);
        bool exact = false;
        for (auto& it : popupItems_) if (equalsCI(it.text, trim(multiSearch_))) exact = true;
        bool createRow = multiCreate_ && !trim(multiSearch_).empty() && !exact;
        float rowH = 34;
        float listH = std::min(rowH * (float)(vis.size() + (createRow ? 1 : 0)) + 8, 300.0f);
        Rect box{popupAnchor_.x, popupAnchor_.b() + 6, popupWidth_, listH + 56};
        if (box.b() > H - 12) box.y = std::max(12.0f, popupAnchor_.y - box.h - 6);
        if (box.r() > W - 12) box.x = W - 12 - box.w;
        if ((in.pressed && !box.contains(in.mx, in.my) && (time - popupOpenedAt_) > 0.05) || key(VK_ESCAPE)) {
            consumeKey(VK_ESCAPE);
            popupKind_ = PopupKind::None;
            consumeMouse();
            repaint = true;
            return;
        }
        g.pushOpacity(fade);
        g.shadow(box, 12, 8, 0.22f);
        g.fillRound(box, 12, night4);
        g.strokeRound(box, 12, hairlineStrong);
        FieldOpts fo;
        fo.icon = Icon::Search;
        FieldResult fr = textField(*this, makeId("multi-search", 0), {box.x + 8, box.y + 8, box.w - 16, 38}, multiSearch_, tr(S::Search), fo);
        Rect inner{box.x + 6, box.y + 52, box.w - 12, listH};
        float off = scrollBegin(makeId("multi-scroll", popupOwner_), inner, rowH * (float)(vis.size() + (createRow ? 1 : 0)));
        int clickedIdx = -1;
        bool createClicked = false;
        for (size_t k = 0; k < vis.size() + (createRow ? 1 : 0); ++k) {
            Rect row{inner.x, inner.y + 4 + rowH * (float)k - off, inner.w, rowH};
            if (row.b() < inner.y || row.y > inner.b()) continue;
            bool over = mouseOver(row);
            if (over) { g.fillRound(row, 8, night3); cursor = Cursor::Hand; }
            if (k == vis.size()) {
                g.icon(Icon::Plus, {row.x + 12, row.cy() - 8, 16, 16}, look.accent);
                g.text(std::wstring(tr(S::Create)) + L" «" + trim(multiSearch_) + L"»", {row.x + 38, row.y, row.w - 46, row.h}, Font::Body, look.accent);
                if (over && in.released && row.contains(in.downX, in.downY)) createClicked = true;
                continue;
            }
            DropItem& it = popupItems_[vis[k]];
            Rect box2{row.x + 10, row.cy() - 8, 16, 16};
            g.fillRound(box2, 4, it.checked ? look.accent : night2);
            g.strokeRound(box2, 4, it.checked ? look.accent : hairlineStrong);
            if (it.checked) g.icon(Icon::Check, box2.inset(2), night0, 2.4f);
            float x = row.x + 36;
            if (!it.initials.empty()) { avatar(*this, x + 9, row.cy(), 9, it.initials, it.color); x += 26; }
            else if (it.icon != Icon::None) { g.icon(it.icon, {x, row.cy() - 8, 16, 16}, it.color.a > 0 ? it.color : snow2); x += 24; }
            else if (it.color.a > 0) { g.circle(x + 5, row.cy(), 4.5f, it.color); x += 18; }
            float hw = it.hint.empty() ? 0 : g.measure(it.hint, Font::Caption) + 10;
            g.text(it.text, {x, row.y, row.r() - x - hw - 8, row.h}, Font::Body, snow1);
            if (hw > 0) g.text(it.hint, {row.r() - hw - 6, row.y, hw, row.h}, Font::Caption, snow3, Align::Right);
            if (over && in.released && row.contains(in.downX, in.downY)) clickedIdx = vis[k];
        }
        scrollEnd();
        if (fr.submitted) {
            if (vis.size() == 1) clickedIdx = vis[0];
            else if (createRow) createClicked = true;
        }
        if (clickedIdx >= 0) {
            popupItems_[clickedIdx].checked = !popupItems_[clickedIdx].checked;
            resultOwner_ = popupOwner_;
            multiToggle_ = clickedIdx;
            consumeMouse();
            repaint = true;
        }
        if (createClicked) {
            resultOwner_ = popupOwner_;
            multiCreated_ = true;
            multiCreateText_ = trim(multiSearch_);
            multiSearch_.clear();
            consumeMouse();
            repaint = true;
        }
        g.popOpacity();
        if (in.released) consumeMouse();
        return;
    }
    Rect box;
    if (popupKind_ == PopupKind::List) {
        float rowH = 36;
        float h = std::min(rowH * (float)popupItems_.size() + 12, 340.0f);
        box = {popupAnchor_.x, popupAnchor_.b() + 6, popupWidth_, h};
        if (box.b() > H - 12) box.y = popupAnchor_.y - h - 6;
        if (box.r() > W - 12) box.x = W - 12 - box.w;
    } else {
        box = {popupAnchor_.x, popupAnchor_.b() + 6, 296, 316};
        if (box.b() > H - 12) box.y = popupAnchor_.y - box.h - 6;
        if (box.r() > W - 12) box.x = W - 12 - box.w;
    }
    bool pressOutside = in.pressed && !box.contains(in.mx, in.my) && (time - popupOpenedAt_) > 0.05;
    if (pressOutside || key(VK_ESCAPE)) {
        consumeKey(VK_ESCAPE);
        popupKind_ = PopupKind::None;
        consumeMouse();
        repaint = true;
        return;
    }
    g.pushOpacity(fade);
    g.pushTranslate(0, (1 - fade) * -4);
    g.shadow(box, 12, 22, 0.9f);
    g.fillRound(box, 12, night4);
    g.strokeRound(box, 12, hairlineStrong);

    if (popupKind_ == PopupKind::List) {
        Rect inner = box.inset(6);
        float rowH = 36;
        float off = scrollBegin(makeId("popup-scroll", popupOwner_), inner, rowH * (float)popupItems_.size());
        for (size_t i = 0; i < popupItems_.size(); ++i) {
            Rect row{inner.x, inner.y + rowH * (float)i - off, inner.w, rowH};
            if (row.b() < inner.y || row.y > inner.b()) continue;
            const DropItem& it = popupItems_[i];
            bool over = mouseOver(row);
            if (over || (int)i == popupSel_) g.fillRound(row, 8, over ? night3 : night3.withAlpha(0.6f));
            if (over) cursor = Cursor::Hand;
            float x = row.x + 12;
            if (it.icon != Icon::None) {
                Color ic = it.color.a > 0 ? it.color : snow2;
                if (it.color.a > 0) iconBadge(*this, {x - 2, row.y + 6, 24, 24}, it.icon, ic, 0.62f);
                else g.icon(it.icon, {x, row.y + 9, 18, 18}, ic);
                x += 30;
            } else if (it.color.a > 0) {
                g.circle(x + 5, row.cy(), 5, it.color);
                x += 20;
            }
            float hintW = it.hint.empty() ? 0 : g.measure(it.hint, Font::Num) + 12;
            g.text(it.text, {x, row.y, row.r() - x - 34 - hintW, rowH}, Font::Body, snow1);
            if (!it.hint.empty()) g.text(it.hint, {row.r() - 34 - hintW, row.y, hintW, rowH}, Font::Num, snow3, Align::Right);
            if ((int)i == popupSel_) g.icon(Icon::Check, {row.r() - 28, row.y + 9, 18, 18}, look.accent);
            if (over && in.released && row.contains(in.downX, in.downY)) {
                resultOwner_ = popupOwner_;
                listResult_ = (int)i;
                popupKind_ = PopupKind::None;
                consumeMouse();
                repaint = true;
            }
        }
        scrollEnd();
    } else {
        // calendar
        Rect head{box.x + 12, box.y + 10, box.w - 24, 34};
        g.text(monthName(popupMonth_.m, true) + L" " + std::to_wstring(popupMonth_.y), head.cutLeft(4), Font::BodyStrong, snow1);
        bool prev = false, next = false;
        Rect pb{head.r() - 68, head.y + 2, 30, 30}, nb{head.r() - 32, head.y + 2, 30, 30};
        if (iconButton(*this, makeId("cal-prev", 0), pb, Icon::ChevLeft, snow2, false, 16)) prev = true;
        if (iconButton(*this, makeId("cal-next", 0), nb, Icon::ChevRight, snow2, false, 16)) next = true;
        if (prev) popupMonth_ = popupMonth_.addMonths(-1);
        if (next) popupMonth_ = popupMonth_.addMonths(1);
        float cw = (box.w - 24) / 7.0f, ch = 34;
        float gy = head.b() + 6;
        for (int i = 0; i < 7; ++i)
            g.text(weekdayShort((i + popupFdow_) % 7), {box.x + 12 + cw * i, gy, cw, 22}, Font::Caption, snow3, Align::Center);
        gy += 24;
        Date first = popupMonth_;
        int lead = (first.weekday() - popupFdow_ + 7) % 7;
        Date start = first.addDays(-lead);
        Date today = Date::today();
        for (int k = 0; k < 42; ++k) {
            Date d = start.addDays(k);
            Rect cell{box.x + 12 + cw * (k % 7), gy + ch * (k / 7), cw, ch};
            Rect dot{cell.cx() - 15, cell.cy() - 15, 30, 30};
            bool inMonth = d.m == popupMonth_.m;
            bool sel = d == popupDate_;
            bool over = mouseOver(dot);
            if (sel) g.fillRound(dot, 15, look.accent);
            else if (over) g.fillRound(dot, 15, night3);
            else if (d == today) g.strokeRound(dot, 15, look.accent.withAlpha(0.6f));
            Color tc = sel ? night0 : (inMonth ? snow1 : snow3);
            g.text(std::to_wstring(d.d), dot, Font::Small, tc, Align::Center);
            if (over) cursor = Cursor::Hand;
            if (over && in.released && dot.contains(in.downX, in.downY)) {
                resultOwner_ = popupOwner_;
                dateResult_ = true;
                dateValue_ = d;
                popupKind_ = PopupKind::None;
                consumeMouse();
                repaint = true;
            }
        }
    }
    g.popTranslate();
    g.popOpacity();
}

// ---------------------------------------------------------------- widgets

bool Ctx::clicked(Id id, const Rect& r, bool over) {
    if (over && in.pressed) active = id;
    bool hit = over && in.released && !drag.started && (active == id || r.contains(in.downX, in.downY));
    if (hit) consumeMouse();
    return hit;
}

static bool clickLogic(Ctx& c, Id id, const Rect& r, bool over) { return c.clicked(id, r, over); }

bool button(Ctx& c, Id id, const Rect& r, std::wstring_view label, Btn style, Icon icon, bool enabled) {
    bool over = enabled && c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = enabled && clickLogic(c, id, r, over);
    float h = c.anim(makeId(id, 1), over ? 1.0f : 0.0f, 22);
    Color bg, fg;
    switch (style) {
        case Btn::Primary: bg = mix(look.accent, snow1, h * 0.16f); fg = night0; break;
        case Btn::Danger: bg = mix(red.withAlpha(0.16f), red.withAlpha(0.26f), h); fg = red; break;
        case Btn::Ghost: bg = night3.withAlpha(h); fg = snow1; break;
        case Btn::Subtle: bg = night3.withAlpha(0.5f + 0.5f * h); fg = snow1; break;
        default: bg = mix(night3, night4, h); fg = snow1; break;
    }
    if (!enabled) { bg = bg.mul(0.5f); fg = fg.mul(0.45f); }
    const Rect& rr = r;
    if (bg.a > 0.001f) c.g.fillRound(rr, radiusS + 2, bg);
    if (style == Btn::Secondary) c.g.strokeRound(rr, radiusS + 2, hairline);
    float tw = c.g.measure(label, Font::BodyStrong);
    float iw = icon != Icon::None ? 18 + (label.empty() ? 0 : 8) : 0;
    float x = r.cx() - (tw + iw) * 0.5f;
    if (icon != Icon::None) { c.g.icon(icon, {x, r.cy() - 9, 18, 18}, fg, 1.8f); x += iw; }
    if (!label.empty()) c.g.text(label, {x, r.y, tw + 2, r.h}, Font::BodyStrong, fg);
    return clicked;
}

bool iconButton(Ctx& c, Id id, const Rect& r, Icon icon, Color fg, bool selected, float iconSize, Color hoverBg) {
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = clickLogic(c, id, r, over);
    float h = c.anim(makeId(id, 1), over || selected ? 1.0f : 0.0f, 22);
    if (h > 0.001f) c.g.fillRound(r, std::min(r.w, r.h) * 0.3f, hoverBg.withAlpha(hoverBg.a * h));
    c.g.icon(icon, {r.cx() - iconSize / 2, r.cy() - iconSize / 2, iconSize, iconSize}, mix(fg, snow1, h * 0.35f));
    return clicked;
}

bool hoverArea(Ctx& c, Id id, const Rect& r, float radius, Color hoverBg, bool selected, Color selectedBg) {
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = clickLogic(c, id, r, over);
    float h = c.anim(makeId(id, 1), over ? 1.0f : 0.0f, 22);
    if (selected) c.g.fillRound(r, radius, selectedBg);
    else if (h > 0.001f) c.g.fillRound(r, radius, hoverBg.withAlpha(hoverBg.a * h));
    return clicked;
}

// Places the IME composition window at the caret (ADR-0002).
static void imeCaret(Ctx& c, float x, float y, float h) {
    if (!c.hwnd) return;
    HIMC imc = ImmGetContext(c.hwnd);
    if (!imc) return;
    float s = c.g.scale();
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = {(LONG)(x * s), (LONG)(y * s)};
    ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand{};
    cand.dwStyle = CFS_EXCLUDE;
    cand.ptCurrentPos = {(LONG)(x * s), (LONG)((y + h) * s)};
    cand.rcArea = {(LONG)(x * s), (LONG)(y * s), (LONG)(x * s + 2), (LONG)((y + h) * s)};
    ImmSetCandidateWindow(imc, &cand);
    ImmReleaseContext(c.hwnd, imc);
}

static void clipboardSet(HWND hwnd, const std::wstring& s) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (h) {
        void* p = GlobalLock(h);
        memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        SetClipboardData(CF_UNICODETEXT, h);
    }
    CloseClipboard();
}

static std::wstring clipboardGet(HWND hwnd) {
    std::wstring out;
    if (!OpenClipboard(hwnd)) return out;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        auto* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) out = p;
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}

FieldResult textField(Ctx& c, Id id, const Rect& r, std::wstring& text, std::wstring_view placeholder, const FieldOpts& o) {
    FieldResult res;
    if (c.interactive()) c.focusables.push_back(id);  // Tab never leaves a dialog
    EditState& st = c.edit(id);
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::IBeam;
    if (c.pendingFocus == id) {
        c.focus = id;
        c.pendingFocus = 0;
        st.anchor = 0;
        st.caret = (int)text.size();
    }
    float padL = 12 + (o.icon != Icon::None ? 26 : 0), padR = 12;
    Rect tr{r.x + padL, r.y, r.w - padL - padR, r.h};
    std::wstring shown = o.password ? std::wstring(text.size(), L'•') : text;
    float textW = c.g.measure(shown, o.font);
    float alignOff = 0;
    if (o.align == Align::Right && textW < tr.w) alignOff = tr.w - textW;
    if (o.align == Align::Center && textW < tr.w) alignOff = (tr.w - textW) * 0.5f;

    if (over && c.in.pressed) {
        bool wasFocused = c.focus == id;
        c.focus = id;
        c.active = id;
        int idx = c.g.hitTest(shown, o.font, c.in.mx - tr.x - alignOff + st.scroll);
        if (c.in.dbl) { st.anchor = 0; st.caret = (int)text.size(); }
        else {
            st.caret = idx;
            if (!c.in.shift || !wasFocused) st.anchor = idx;
        }
        st.dragging = true;
    }
    if (st.dragging && c.in.down && c.active == id) {
        st.caret = c.g.hitTest(shown, o.font, c.in.mx - tr.x - alignOff + st.scroll);
    }
    if (!c.in.down) st.dragging = false;
    bool wasFocused = c.focus == id;
    if (c.in.pressed && !over && c.focus == id && c.interactive()) c.focus = 0;
    if (c.focus == id && c.consumeKey(VK_ESCAPE)) c.focus = 0;

    bool focused = c.focus == id;
    res.focused = focused;
    res.blurred = wasFocused && !focused;
    st.caret = std::clamp(st.caret, 0, (int)text.size());
    st.anchor = std::clamp(st.anchor, 0, (int)text.size());

    if (focused) {
        c.textFocused = true;
        auto delSel = [&]() -> bool {
            if (st.caret == st.anchor) return false;
            int a = std::min(st.caret, st.anchor), b = std::max(st.caret, st.anchor);
            text.erase(a, b - a);
            st.caret = st.anchor = a;
            return true;
        };
        for (wchar_t ch : c.in.chars) {
            if (ch < 32 || ch == 127) continue;
            if (o.digitsOnly && (ch < L'0' || ch > L'9')) continue;
            bool removed = delSel();
            if ((int)text.size() >= o.maxLen) { if (removed) res.changed = true; continue; }
            text.insert(text.begin() + st.caret, ch);
            st.caret++;
            st.anchor = st.caret;
            res.changed = true;
        }
        std::vector<unsigned> keep;
        for (unsigned k : c.in.keys) {
            bool used = true;
            bool shift = c.in.shift, ctrl = c.in.ctrl;
            auto moveTo = [&](int p) { st.caret = std::clamp(p, 0, (int)text.size()); if (!shift) st.anchor = st.caret; };
            auto wordLeft = [&]() { int p = st.caret; while (p > 0 && text[p - 1] == L' ') --p; while (p > 0 && text[p - 1] != L' ') --p; return p; };
            auto wordRight = [&]() { int p = st.caret, n = (int)text.size(); while (p < n && text[p] != L' ') ++p; while (p < n && text[p] == L' ') ++p; return p; };
            switch (k) {
                case VK_BACK:
                    if (!delSel() && st.caret > 0) {
                        int from = ctrl ? wordLeft() : st.caret - 1;
                        text.erase(from, st.caret - from);
                        st.caret = st.anchor = from;
                    }
                    res.changed = true;
                    break;
                case VK_DELETE:
                    if (!delSel() && st.caret < (int)text.size()) text.erase(st.caret, 1);
                    res.changed = true;
                    break;
                case VK_LEFT:
                    if (!shift && st.caret != st.anchor) moveTo(std::min(st.caret, st.anchor));
                    else moveTo(ctrl ? wordLeft() : st.caret - 1);
                    break;
                case VK_RIGHT:
                    if (!shift && st.caret != st.anchor) moveTo(std::max(st.caret, st.anchor));
                    else moveTo(ctrl ? wordRight() : st.caret + 1);
                    break;
                case VK_HOME: moveTo(0); break;
                case VK_END: moveTo((int)text.size()); break;
                case VK_RETURN: res.submitted = true; used = false; break;
                case 'A': if (ctrl) { st.anchor = 0; st.caret = (int)text.size(); } else used = false; break;
                case 'C':
                case 'X':
                    if (ctrl && !o.password && st.caret != st.anchor) {
                        int a = std::min(st.caret, st.anchor), b = std::max(st.caret, st.anchor);
                        clipboardSet(c.hwnd, text.substr(a, b - a));
                        if (k == 'X') { delSel(); res.changed = true; }
                    } else used = ctrl;
                    break;
                case 'V':
                    if (ctrl) {
                        std::wstring clip = clipboardGet(c.hwnd);
                        std::wstring clean;
                        for (wchar_t ch : clip) {
                            if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
                            if (o.digitsOnly && (ch < L'0' || ch > L'9')) continue;
                            if (ch >= 32) clean += ch;
                        }
                        delSel();
                        size_t room = (size_t)std::max(0, o.maxLen - (int)text.size());
                        clean = clean.substr(0, room);
                        text.insert(st.caret, clean);
                        st.caret += (int)clean.size();
                        st.anchor = st.caret;
                        res.changed = true;
                    } else used = false;
                    break;
                default: used = false; break;
            }
            if (!used) keep.push_back(k);
        }
        c.in.keys = keep;
        shown = o.password ? std::wstring(text.size(), L'•') : text;
        textW = c.g.measure(shown, o.font);
        alignOff = 0;
        if (o.align == Align::Right && textW < tr.w) alignOff = tr.w - textW;
        if (o.align == Align::Center && textW < tr.w) alignOff = (tr.w - textW) * 0.5f;
    }

    // keep caret visible
    float cx = c.g.caretX(shown, o.font, st.caret);
    if (cx - st.scroll > tr.w - 2) st.scroll = cx - tr.w + 2;
    if (cx - st.scroll < 0) st.scroll = cx;
    if (textW <= tr.w) st.scroll = 0;

    // draw
    float fh = c.anim(makeId(id, 2), focused ? 1.0f : (over ? 0.5f : 0.0f), 20);
    if (!o.flat) {
        c.g.fillRound(r, radiusS + 2, mix(night3, rgb(0x262D3B), fh));
        Color border = o.error ? red.withAlpha(0.8f) : mix(hairline, look.accent.withAlpha(0.65f), focused ? fh : 0.0f);
        c.g.strokeRound(r, radiusS + 2, border, focused ? 1.5f : 1.0f);
    }
    if (o.icon != Icon::None) c.g.icon(o.icon, {r.x + 12, r.cy() - 9, 18, 18}, snow3);
    c.g.pushClip(tr);
    float lh = c.g.lineHeight(o.font);
    float ty = r.cy() - lh / 2;
    if (focused && st.caret != st.anchor) {
        float a = c.g.caretX(shown, o.font, std::min(st.caret, st.anchor));
        float b = c.g.caretX(shown, o.font, std::max(st.caret, st.anchor));
        c.g.fill({tr.x + alignOff + a - st.scroll, ty, b - a, lh}, frostDeep.withAlpha(0.55f));
    }
    if (text.empty()) {
        if (!placeholder.empty()) c.g.text(placeholder, {tr.x, r.y, tr.w, r.h}, o.font, snow3, o.align);
    } else {
        c.g.text(shown, {tr.x + alignOff - st.scroll, r.y, textW + 4, r.h}, o.font, o.textColor, Align::Left, false);
    }
    if (focused) {
        c.wantsCaret = true;
        double phase = std::fmod(c.time, 1.06);
        float x = tr.x + alignOff + cx - st.scroll;
        imeCaret(c, x, ty, lh);
        if (phase < 0.6) c.g.fill({std::round(x * c.g.scale()) / c.g.scale(), ty + 1, 1.5f, lh - 2}, look.accent);
    }
    c.g.popClip();
    return res;
}

bool toggle(Ctx& c, Id id, const Rect& r, bool& value) {
    Rect sw{r.r() - 40, r.cy() - 11, 40, 22};
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = clickLogic(c, id, r, over);
    if (clicked) value = !value;
    float t = c.anim(makeId(id, 3), value ? 1.0f : 0.0f, 20);
    c.g.fillRound(sw, 11, mix(night4, look.accent, t));
    c.g.strokeRound(sw, 11, hairline);
    float kx = sw.x + 11 + t * 18;
    c.g.circle(kx, sw.cy(), 8, mix(snow2, night0, t));
    return clicked;
}

int segmented(Ctx& c, Id id, const Rect& r, const std::vector<std::wstring>& items, int sel, Color accent) {
    if (items.empty()) return sel;
    c.g.fillRound(r, radiusS + 2, night3);
    float w = r.w / (float)items.size();
    float pos = c.anim(makeId(id, 4), (float)sel, 20);
    Rect pill{r.x + 3 + w * pos, r.y + 3, w - 6, r.h - 6};
    c.g.fillRound(pill, radiusS, night4);
    c.g.strokeRound(pill, radiusS, hairlineStrong);
    int out = sel;
    for (size_t i = 0; i < items.size(); ++i) {
        Rect cell{r.x + w * (float)i, r.y, w, r.h};
        bool over = c.mouseOver(cell);
        if (over) c.cursor = Cursor::Hand;
        if (clickLogic(c, makeId((int64_t)i, id), cell, over)) out = (int)i;
        bool on = (int)i == sel;
        c.g.text(items[i], cell.inset(6, 0), on ? Font::BodyStrong : Font::Body, on ? (accent.a > 0 ? mix(snow1, accent, 0.0f) : snow1) : (over ? snow1 : snow2), Align::Center);
    }
    return out;
}

bool swatch(Ctx& c, Id id, const Rect& r, Color col, bool selected) {
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = clickLogic(c, id, r, over);
    float rad = std::min(r.w, r.h) / 2;
    float s = c.anim(makeId(id, 5), selected ? 1.0f : (over ? 0.4f : 0.0f), 20);
    if (s > 0.01f) c.g.ring(r.cx(), r.cy(), rad - 1, col.withAlpha(0.35f + 0.65f * s), 2);
    c.g.circle(r.cx(), r.cy(), rad - 5, col);
    if (selected) c.g.icon(Icon::Check, {r.cx() - 7, r.cy() - 7, 14, 14}, night0, 2.4f);
    return clicked;
}

bool dropdown(Ctx& c, Id id, const Rect& r, const std::vector<DropItem>& items, int& sel, std::wstring_view placeholder) {
    bool changed = false;
    int res;
    if (c.takeListResult(id, res)) { if (res != sel) changed = true; sel = res; }
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool open = c.popupOpenFor(id);
    if (clickLogic(c, id, r, over) && !open) c.openList(id, r, items, sel);
    float h = c.anim(makeId(id, 6), over || open ? 1.0f : 0.0f, 20);
    c.g.fillRound(r, radiusS + 2, mix(night3, rgb(0x262D3B), h));
    c.g.strokeRound(r, radiusS + 2, open ? look.accent.withAlpha(0.6f) : hairline, open ? 1.5f : 1.0f);
    float x = r.x + 12;
    if (sel >= 0 && sel < (int)items.size()) {
        const DropItem& it = items[sel];
        if (it.icon != Icon::None) {
            if (it.color.a > 0) iconBadge(c, {x - 2, r.cy() - 12, 24, 24}, it.icon, it.color, 0.62f);
            else c.g.icon(it.icon, {x, r.cy() - 9, 18, 18}, snow2);
            x += 30;
        } else if (it.color.a > 0) {
            c.g.circle(x + 5, r.cy(), 5, it.color);
            x += 20;
        }
        c.g.text(it.text, {x, r.y, r.r() - x - 34, r.h}, Font::Body, snow1);
    } else {
        c.g.text(placeholder, {x, r.y, r.r() - x - 34, r.h}, Font::Body, snow3);
    }
    c.g.icon(open ? Icon::ChevUp : Icon::ChevDown, {r.r() - 30, r.cy() - 8, 16, 16}, snow3);
    return changed;
}

bool dateField(Ctx& c, Id id, const Rect& r, Date& d, int fdow, std::wstring_view placeholder, bool clearable) {
    bool changed = false;
    Date nd;
    if (c.takeDateResult(id, nd)) { changed = !(nd == d); d = nd; }
    bool over = c.mouseOver(r);
    Rect clr{r.r() - 30, r.cy() - 12, 24, 24};
    bool overClr = clearable && d.set() && c.mouseOver(clr);
    if (over) c.cursor = Cursor::Hand;
    bool open = c.popupOpenFor(id);
    if (overClr && c.clicked(makeId(id, 9), clr, true)) { d = Date{}; return true; }
    if (clickLogic(c, id, r, over) && !open) c.openCalendar(id, r, d, fdow);
    float h = c.anim(makeId(id, 6), over || open ? 1.0f : 0.0f, 20);
    c.g.fillRound(r, radiusS + 2, mix(night3, rgb(0x262D3B), h));
    c.g.strokeRound(r, radiusS + 2, open ? look.accent.withAlpha(0.6f) : hairline, open ? 1.5f : 1.0f);
    c.g.icon(Icon::Calendar, {r.x + 10, r.cy() - 8, 16, 16}, snow3);
    if (d.set()) c.g.text(dateRelative(d, Date::today()), {r.x + 34, r.y, r.w - 66, r.h}, Font::Body, snow1);
    else c.g.text(placeholder, {r.x + 34, r.y, r.w - 44, r.h}, Font::Body, snow3);
    if (clearable && d.set() && (over || overClr)) c.g.icon(Icon::Close, {clr.cx() - 7, clr.cy() - 7, 14, 14}, overClr ? snow1 : snow3);
    return changed;
}

void card(Ctx& c, const Rect& r, Color bg) {
    c.g.fillRound(r, radiusM, bg);
    c.g.strokeRound(r, radiusM, hairline);
}

void sectionLabel(Ctx& c, const Rect& r, std::wstring_view text) {
    std::wstring up(text);
    for (auto& ch : up) {
        if (ch >= L'a' && ch <= L'z') ch -= 32;
        else if (ch >= 0x430 && ch <= 0x44F) ch -= 32;
        else if (ch == 0x451) ch = 0x401;
    }
    c.g.text(up, r, Font::Label, snow3);
}

void iconBadge(Ctx& c, const Rect& r, Icon icon, Color col, float iconScale) {
    float d = std::min(r.w, r.h);
    c.g.circle(r.cx(), r.cy(), d / 2, col.withAlpha(0.16f));
    float is = d * iconScale;
    c.g.icon(icon, {r.cx() - is / 2, r.cy() - is / 2, is, is}, col, 1.8f);
}


// ---------------------------------------------------------------- Scrolls widgets

float buttonWidth(Ctx& c, std::wstring_view label, Icon icon) {
    return c.g.measure(label, Font::BodyStrong) + (icon != Icon::None ? 26 : 0) + 32;
}

bool checkbox(Ctx& c, Id id, const Rect& r, bool& value, std::wstring_view label, Color accent) {
    bool over = c.mouseOver(r);
    if (over) c.cursor = Cursor::Hand;
    bool clicked = c.clicked(id, r, over);
    if (clicked) value = !value;
    Rect b{r.x, r.cy() - 8, 16, 16};
    float t = c.anim(makeId(id, 3), value ? 1.0f : 0.0f, 24);
    c.g.fillRound(b, 4, mix(night2, accent, t));
    c.g.strokeRound(b, 4, mix(over ? snow3 : hairlineStrong, accent, t));
    if (t > 0.3f) c.g.icon(Icon::Check, b.inset(2), night0.withAlpha(t), 2.4f);
    if (!label.empty()) c.g.text(label, {r.x + 26, r.y, r.w - 26, r.h}, Font::Body, snow1);
    return clicked;
}

bool splitter(Ctx& c, Id id, const Rect& bar, float& value, float minV, float maxV, bool leftSide, bool* dbl) {
    bool over = c.mouseOver(bar);
    EditState& st = c.edit(id);
    if (over) c.cursor = Cursor::SizeWE;
    if (over && c.in.pressed) {
        if (c.in.dbl && dbl) { *dbl = true; c.consumeMouse(); return true; }
        c.active = id;
        st.scroll = value;
        st.keepX = c.in.mx;
        c.consumeMouse();
    }
    bool changed = false;
    if (c.active == id && c.in.down) {
        float dx = c.in.mx - st.keepX;
        float nv = std::clamp(st.scroll + (leftSide ? dx : -dx), minV, maxV);
        if (nv != value) { value = nv; changed = true; }
        c.cursor = Cursor::SizeWE;
        c.repaint = true;
    }
    float h = c.anim(makeId(id, 1), over || c.active == id ? 1.0f : 0.0f, 20);
    if (h > 0.01f) c.g.fill({bar.cx() - 1, bar.y + 8, 2, bar.h - 16}, look.accent.withAlpha(0.45f * h));
    return changed;
}

void avatar(Ctx& c, float cx, float cy, float radius, const std::wstring& initials, Color col) {
    c.g.circle(cx, cy, radius, mix(night2, col, 0.22f));
    Font f = radius >= 13 ? Font::BodyStrong : (radius >= 10 ? Font::Caption : Font::Tiny);
    c.g.text(initials, {cx - radius, cy - radius, radius * 2, radius * 2}, f, col, Align::Center, false);
}

float avatarStack(Ctx& c, float x, float cy, float radius, const std::vector<std::pair<std::wstring, Color>>& people, int maxShown) {
    float step = radius * 2 - 5;
    int n = (int)people.size(), shown = std::min(n, maxShown);
    for (int i = 0; i < shown; ++i) {
        float cx = x + radius + step * i;
        c.g.circle(cx, cy, radius + 1.5f, night2);
        avatar(c, cx, cy, radius, people[i].first, people[i].second);
    }
    float w = shown ? radius * 2 + step * (shown - 1) : 0;
    if (n > shown) {
        std::wstring more = L"+" + std::to_wstring(n - shown);
        c.g.text(more, {x + w + 4, cy - 8, 30, 16}, Font::Tiny, snow3);
        w += 4 + c.g.measure(more, Font::Tiny);
    }
    return w;
}

float chipWidth(Ctx& c, const std::wstring& text, Icon icon, bool closable) {
    return c.g.measure(text, Font::Caption) + 22 + (icon != Icon::None ? 18 : 10) + (closable ? 16 : 0);
}

int chip(Ctx& c, Id id, const Rect& r, const std::wstring& text, Color dot, Icon icon, bool closable, bool selected) {
    bool over = c.mouseOver(r);
    Rect xr{r.r() - 20, r.cy() - 8, 16, 16};
    bool overX = closable && c.mouseOver(xr);
    if (over) c.cursor = Cursor::Hand;
    float h = c.anim(makeId(id, 1), over ? 1.0f : 0.0f, 22);
    Color bg = selected ? mix(night3, dot.a > 0 ? dot : look.accent, 0.22f) : mix(night3, night4, h);
    c.g.fillRound(r, r.h / 2, bg);
    if (selected) c.g.strokeRound(r, r.h / 2, (dot.a > 0 ? dot : look.accent).withAlpha(0.45f));
    float x = r.x + 10;
    if (icon != Icon::None) { c.g.icon(icon, {x - 1, r.cy() - 7, 14, 14}, dot.a > 0 ? dot : snow2); x += 18; }
    else if (dot.a > 0) { c.g.circle(x + 3, r.cy(), 3.5f, dot); x += 12; }
    c.g.text(text, {x, r.y, r.r() - x - (closable ? 20 : 8), r.h}, Font::Caption, snow1);
    if (closable) c.g.icon(Icon::Close, xr.inset(3), overX ? snow1 : snow3, 1.6f);
    if (overX && c.clicked(makeId(id, 2), xr, true)) return 2;
    if (c.clicked(id, r, over)) return 1;
    return 0;
}

// Status glyphs (ADR-0003): shape and colour both carry the status.
void statusGlyph(Ctx& c, float cx, float cy, float r, int cat, Color col) {
    const float kPi = 3.14159265f;
    switch (cat) {
        case 0: c.g.ring(cx, cy, r - 0.75f, col, 1.5f); break;
        case 1: c.g.ring(cx, cy, r - 0.75f, col, 1.5f); c.g.pie(cx, cy, r - 2.6f, 0, kPi, col); break;
        case 2:
            c.g.ring(cx, cy, r - 0.75f, col, 1.5f);
            c.g.line(cx - r * 0.28f, cy - r * 0.38f, cx - r * 0.28f, cy + r * 0.38f, col, 1.6f);
            c.g.line(cx + r * 0.28f, cy - r * 0.38f, cx + r * 0.28f, cy + r * 0.38f, col, 1.6f);
            break;
        case 3:
            c.g.ring(cx, cy, r - 0.75f, col, 1.5f);
            c.g.circle(cx, cy, r * 0.34f, col);
            break;
        case 4:
            c.g.circle(cx, cy, r, col);
            c.g.icon(Icon::Check, {cx - r * 0.75f, cy - r * 0.75f, r * 1.5f, r * 1.5f}, night0, 2.4f);
            break;
        default:
            c.g.ring(cx, cy, r - 0.75f, col, 1.5f);
            c.g.line(cx - r * 0.5f, cy + r * 0.5f, cx + r * 0.5f, cy - r * 0.5f, col, 1.5f);
            break;
    }
}

void effortBars(Ctx& c, float x, float cy, int effort, Color col) {
    for (int i = 0; i < 4; ++i) {
        float h = 4.0f + 2.5f * i;
        c.g.fillRound({x + i * 4.5f, cy + 6 - h, 3, h}, 1, i < effort ? col : col.withAlpha(0.18f));
    }
}

void importanceFlag(Ctx& c, float x, float cy, float h, Color col) {
    c.g.icon(Icon::Flag, {x, cy - h / 2, h, h}, col, 1.9f);
}

// ---------------------------------------------------------------- TextArea (ADR-0002)

float textAreaHeight(Ctx& c, const std::wstring& text, float width, const AreaOpts& o) {
    float tw = std::max(10.0f, width - 2 * o.pad);
    float ch = c.g.richText(text.empty() ? std::wstring(L" ") : text, {}, {0, 0, tw, 0}, o.font, snow1, true);
    if (!text.empty() && text.back() == L'\n') ch += c.g.lineHeight(o.font);
    return std::clamp(ch + 2 * o.pad, o.minH, o.maxH);
}

static bool isWordCh(wchar_t ch) { return iswalnum(ch) || ch == L'_'; }

AreaResult textArea(Ctx& c, Id id, const Rect& r, std::wstring& text, std::wstring_view placeholder, const AreaOpts& o) {
    AreaResult res;
    if (c.interactive()) c.focusables.push_back(id);  // Tab never leaves a dialog
    EditState& st = c.edit(id);
    float tw = std::max(10.0f, r.w - 2 * o.pad);
    float contentH = c.g.richText(text.empty() ? std::wstring(L" ") : text, {}, {0, 0, tw, 0}, o.font, snow1, true);
    if (!text.empty() && text.back() == L'\n') contentH += c.g.lineHeight(o.font);
    float areaH = std::clamp(contentH + 2 * o.pad, o.minH, o.maxH);
    Rect box{r.x, r.y, r.w, areaH};
    res.height = areaH;
    Rect tr{box.x + o.pad, box.y + o.pad, tw, areaH - 2 * o.pad};
    bool over = c.mouseOver(box);
    if (over) c.cursor = Cursor::IBeam;
    if (c.pendingFocus == id) {
        c.focus = id;
        c.pendingFocus = 0;
        st.caret = st.anchor = (int)text.size();
    }
    float maxScroll = std::max(0.0f, contentH - tr.h);
    auto hit = [&]() { return c.g.hitTestWrapped(text, o.font, tw, c.in.mx - tr.x, c.in.my - tr.y + st.scroll); };
    bool wasFocused = c.focus == id;
    if (over && c.in.pressed) {
        c.focus = id;
        c.active = id;
        int idx = hit();
        if (c.in.dbl) {
            int a = idx, b = idx;
            while (a > 0 && isWordCh(text[a - 1])) --a;
            while (b < (int)text.size() && isWordCh(text[b])) ++b;
            st.anchor = a;
            st.caret = b;
        } else {
            st.caret = idx;
            if (!c.in.shift || !wasFocused) st.anchor = idx;
        }
        st.dragging = true;
        st.keepX = -1;
    }
    if (st.dragging && c.in.down && c.active == id) {
        st.caret = hit();
        if (c.in.my < tr.y) st.scroll = std::max(0.0f, st.scroll - 6);
        if (c.in.my > tr.b()) st.scroll = std::min(maxScroll, st.scroll + 6);
        c.repaint = true;
    }
    if (!c.in.down) st.dragging = false;
    if (c.in.pressed && !over && c.focus == id && c.interactive()) c.focus = 0;
    if (c.focus == id && c.consumeKey(VK_ESCAPE)) c.focus = 0;
    bool focused = c.focus == id;
    res.focused = focused;
    res.blurred = wasFocused && !focused;
    st.caret = std::clamp(st.caret, 0, (int)text.size());
    st.anchor = std::clamp(st.anchor, 0, (int)text.size());

    if (focused) {
        c.textFocused = true;
        auto snapshot = [&]() {
            if (c.time - st.lastEdit > 0.9 || st.undo.empty()) {
                st.undo.push_back({text, st.caret});
                if (st.undo.size() > 200) st.undo.erase(st.undo.begin());
                st.redo.clear();
            }
            st.lastEdit = c.time;
        };
        auto delSel = [&]() -> bool {
            if (st.caret == st.anchor) return false;
            int a = std::min(st.caret, st.anchor), b = std::max(st.caret, st.anchor);
            text.erase(a, b - a);
            st.caret = st.anchor = a;
            return true;
        };
        auto insert = [&](const std::wstring& s) {
            snapshot();
            delSel();
            size_t room = (size_t)std::max(0, o.maxLen - (int)text.size());
            std::wstring add = s.substr(0, room);
            text.insert(st.caret, add);
            st.caret += (int)add.size();
            st.anchor = st.caret;
            res.changed = true;
            st.keepX = -1;
        };
        std::wstring typed;
        for (wchar_t ch : c.in.chars) if (ch >= 32 && ch != 127) typed += ch;
        if (!typed.empty()) insert(typed);
        std::vector<unsigned> keep;
        for (unsigned k : c.in.keys) {
            bool used = true, shift = c.in.shift, ctrl = c.in.ctrl;
            auto moveTo = [&](int p) { st.caret = std::clamp(p, 0, (int)text.size()); if (!shift) st.anchor = st.caret; };
            auto wordLeft = [&]() { int p = st.caret; while (p > 0 && !isWordCh(text[p - 1])) --p; while (p > 0 && isWordCh(text[p - 1])) --p; return p; };
            auto wordRight = [&]() { int p = st.caret, n = (int)text.size(); while (p < n && isWordCh(text[p])) ++p; while (p < n && !isWordCh(text[p])) ++p; return p; };
            auto lineStart = [&]() { int p = st.caret; while (p > 0 && text[p - 1] != L'\n') --p; return p; };
            auto lineEnd = [&]() { int p = st.caret, n = (int)text.size(); while (p < n && text[p] != L'\n') ++p; return p; };
            auto vertical = [&](int lines) {
                float x, y, h;
                c.g.caretWrapped(text, o.font, tw, st.caret, x, y, h);
                if (st.keepX < 0) st.keepX = x;
                moveTo(c.g.lineStartWrapped(text, o.font, tw, st.caret, lines, st.keepX));
            };
            switch (k) {
                case VK_BACK:
                    snapshot();
                    if (!delSel() && st.caret > 0) {
                        int from = ctrl ? wordLeft() : st.caret - 1;
                        text.erase(from, st.caret - from);
                        st.caret = st.anchor = from;
                    }
                    res.changed = true;
                    break;
                case VK_DELETE:
                    snapshot();
                    if (!delSel() && st.caret < (int)text.size()) {
                        int to = ctrl ? wordRight() : st.caret + 1;
                        text.erase(st.caret, to - st.caret);
                    }
                    res.changed = true;
                    break;
                case VK_LEFT:
                    st.keepX = -1;
                    if (!shift && st.caret != st.anchor) moveTo(std::min(st.caret, st.anchor));
                    else moveTo(ctrl ? wordLeft() : st.caret - 1);
                    break;
                case VK_RIGHT:
                    st.keepX = -1;
                    if (!shift && st.caret != st.anchor) moveTo(std::max(st.caret, st.anchor));
                    else moveTo(ctrl ? wordRight() : st.caret + 1);
                    break;
                case VK_UP: vertical(-1); break;
                case VK_DOWN: vertical(1); break;
                case VK_PRIOR: vertical(-10); break;
                case VK_NEXT: vertical(10); break;
                case VK_HOME: st.keepX = -1; moveTo(ctrl ? 0 : lineStart()); break;
                case VK_END: st.keepX = -1; moveTo(ctrl ? (int)text.size() : lineEnd()); break;
                case VK_RETURN:
                    if (ctrl) { res.submitted = true; break; }
                    {
                        // continue lists and checkboxes (Markdown-lite)
                        int ls = lineStart();
                        std::wstring line = text.substr(ls, st.caret - ls);
                        std::wstring prefix;
                        size_t sp = 0;
                        while (sp < line.size() && line[sp] == L' ') ++sp;
                        std::wstring body = line.substr(sp);
                        if (body.rfind(L"- [ ] ", 0) == 0 || body.rfind(L"- [x] ", 0) == 0) prefix = line.substr(0, sp) + L"- [ ] ";
                        else if (body.rfind(L"[ ] ", 0) == 0 || body.rfind(L"[x] ", 0) == 0) prefix = line.substr(0, sp) + L"[ ] ";
                        else if (body.rfind(L"- ", 0) == 0) prefix = line.substr(0, sp) + L"- ";
                        else if (body.rfind(L"* ", 0) == 0) prefix = line.substr(0, sp) + L"* ";
                        if (!prefix.empty() && trim(body) == trim(prefix)) {
                            // empty list item: end the list
                            snapshot();
                            text.erase(ls, st.caret - ls);
                            st.caret = st.anchor = ls;
                            res.changed = true;
                        } else {
                            insert(L"\n" + prefix);
                        }
                    }
                    break;
                case 'A': if (ctrl) { st.anchor = 0; st.caret = (int)text.size(); } else used = false; break;
                case 'C':
                case 'X':
                    if (ctrl && st.caret != st.anchor) {
                        int a = std::min(st.caret, st.anchor), b = std::max(st.caret, st.anchor);
                        clipboardSet(c.hwnd, text.substr(a, b - a));
                        if (k == 'X') { snapshot(); delSel(); res.changed = true; }
                    } else used = ctrl;
                    break;
                case 'V':
                    if (ctrl) {
                        std::wstring clip = clipboardGet(c.hwnd), clean;
                        for (wchar_t ch : clip) {
                            if (ch == L'\r') continue;
                            if (ch == L'\t') ch = L' ';
                            if (ch >= 32 || ch == L'\n') clean += ch;
                        }
                        st.lastEdit = 0;
                        insert(clean);
                        st.lastEdit = 0;
                    } else used = false;
                    break;
                case 'Z':
                    if (ctrl && !st.undo.empty()) {
                        st.redo.push_back({text, st.caret});
                        text = st.undo.back().first;
                        st.caret = st.anchor = std::min(st.undo.back().second, (int)text.size());
                        st.undo.pop_back();
                        st.lastEdit = 0;
                        res.changed = true;
                    } else used = ctrl;
                    break;
                case 'Y':
                    if (ctrl && !st.redo.empty()) {
                        st.undo.push_back({text, st.caret});
                        text = st.redo.back().first;
                        st.caret = st.anchor = std::min(st.redo.back().second, (int)text.size());
                        st.redo.pop_back();
                        st.lastEdit = 0;
                        res.changed = true;
                    } else used = ctrl;
                    break;
                case VK_TAB: used = false; break;
                default: used = ctrl && k >= 'A' && k <= 'Z' && k != 'N' && k != 'K' && k != 'S'; break;
            }
            if (!used) keep.push_back(k);
        }
        c.in.keys = keep;
        if (res.changed) {
            contentH = c.g.richText(text.empty() ? std::wstring(L" ") : text, {}, {0, 0, tw, 0}, o.font, snow1, true);
            if (!text.empty() && text.back() == L'\n') contentH += c.g.lineHeight(o.font);
            maxScroll = std::max(0.0f, contentH - tr.h);
        }
    }
    // wheel scroll when the content is taller than the box
    if (over && c.in.wheel != 0 && maxScroll > 0) {
        st.scroll = std::clamp(st.scroll - c.in.wheel / 120.0f * 48.0f, 0.0f, maxScroll);
        c.in.wheel = 0;
    }
    float cx = 0, cy = 0, chh = 0;
    c.g.caretWrapped(text, o.font, tw, st.caret, cx, cy, chh);
    if (focused && (res.changed || c.in.keys.size() || st.dragging)) {
        if (cy - st.scroll > tr.h - chh) st.scroll = cy - tr.h + chh;
        if (cy - st.scroll < 0) st.scroll = cy;
    }
    st.scroll = std::clamp(st.scroll, 0.0f, maxScroll);

    // draw
    float fh = c.anim(makeId(id, 2), focused ? 1.0f : (over ? 0.5f : 0.0f), 20);
    if (!o.flat) {
        c.g.fillRound(box, radiusS + 2, mix(night3, rgb(0x262D3B), fh));
        c.g.strokeRound(box, radiusS + 2, mix(hairline, look.accent.withAlpha(0.65f), focused ? fh : 0.0f), focused ? 1.5f : 1.0f);
    } else if (focused || fh > 0.01f) {
        c.g.fillRound(box, radiusS + 2, night3.withAlpha(0.35f * fh));
    }
    c.g.pushClip({tr.x - 2, tr.y - 2, tr.w + 4, tr.h + 4});
    if (focused && st.caret != st.anchor) {
        for (auto& rr : c.g.rangeRectsWrapped(text, o.font, tw, std::min(st.caret, st.anchor), std::max(st.caret, st.anchor)))
            c.g.fill({tr.x + rr.x, tr.y + rr.y - st.scroll, rr.w, rr.h}, frostDeep.withAlpha(0.55f));
    }
    if (text.empty()) c.g.richText(std::wstring(placeholder), {}, {tr.x, tr.y, tw, tr.h}, o.font, snow3);
    else c.g.richText(text, {}, {tr.x, tr.y - st.scroll, tw, contentH}, o.font, o.textColor);
    if (focused) {
        c.wantsCaret = true;
        float x = tr.x + cx, y = tr.y + cy - st.scroll;
        imeCaret(c, x, y, chh);
        if (std::fmod(c.time, 1.06) < 0.6) c.g.fill({std::round(x * c.g.scale()) / c.g.scale(), y + 1, 1.5f, chh - 2}, look.accent);
    }
    c.g.popClip();
    if (maxScroll > 0) {
        float thumbH = std::max(24.0f, tr.h * tr.h / contentH);
        float tpos = st.scroll / maxScroll;
        c.g.fillRound({box.r() - 5, tr.y + (tr.h - thumbH) * tpos, 3, thumbH}, 1.5f, snow3.withAlpha(0.45f));
    }
    return res;
}

// ---------------------------------------------------------------- Markdown-lite rendering (ADR-0009)

float drawMarkdown(Ctx& c, Id id, const Rect& r, const std::wstring& src, Color base, int* toggled, bool measureOnly, Font bodyFont) {
    std::vector<MdLine> lines = mdParse(src);
    float y = r.y;
    float bodyLh = c.g.lineHeight(bodyFont);
    bool first = true;
    for (auto& L : lines) {
        if (!measureOnly && r.h > 0 && y > r.b() + 4) break;
        Font f = bodyFont;
        Color col = base;
        float indent = L.indent * 16.0f;
        float marker = 0;
        switch (L.kind) {
            case MdKind::H1: f = Font::H1; if (!first) y += 6; break;
            case MdKind::H2: f = Font::H2; if (!first) y += 4; break;
            case MdKind::H3: f = Font::H3; if (!first) y += 2; break;
            case MdKind::Code: f = Font::Mono; col = snow2; break;
            case MdKind::Quote: col = snow2; marker = 12; break;
            case MdKind::Bullet: case MdKind::Number: case MdKind::Check: marker = 20; break;
            default: break;
        }
        first = false;
        if (L.kind == MdKind::Blank) { y += bodyLh * 0.5f; continue; }
        if (L.kind == MdKind::Rule) {
            if (!measureOnly) c.g.line(r.x, y + 7, r.r(), y + 7, hairlineStrong);
            y += 14;
            continue;
        }
        float x = r.x + indent + marker;
        float w = std::max(20.0f, r.r() - x);
        std::vector<Gfx::Span> spans;
        for (auto& s : L.spans) spans.push_back({s.start, s.len, s.style});
        bool strike = L.kind == MdKind::Check && L.checked;
        if (strike) col = snow3;
        float h = c.g.richText(L.text, spans, {x, y, w, 0}, f, col, true, strike);
        float lh = c.g.lineHeight(f);
        if (!measureOnly) {
            if (L.kind == MdKind::Code) c.g.fillRound({r.x - 4, y - 1, r.w + 8, h + 2}, 4, night3.withAlpha(0.7f));
            if (L.kind == MdKind::Quote) c.g.fill({r.x + indent, y + 2, 2.5f, h - 4}, look.accent.withAlpha(0.5f));
            float my = y + lh * 0.5f;
            if (L.kind == MdKind::Bullet) c.g.circle(r.x + indent + 7, my, 2.4f, snow2);
            if (L.kind == MdKind::Number)
                c.g.text(std::to_wstring(L.number) + L".", {r.x + indent - 4, y, 22, lh}, Font::Num, snow2, Align::Right);
            if (L.kind == MdKind::Check) {
                Rect b{r.x + indent + 1, my - 7, 14, 14};
                bool over = c.mouseOver(b.inset(-3));
                if (over) c.cursor = Cursor::Hand;
                c.g.fillRound(b, 3.5f, L.checked ? look.accent : (over ? night4 : night3));
                c.g.strokeRound(b, 3.5f, L.checked ? look.accent : hairlineStrong);
                if (L.checked) c.g.icon(Icon::Check, b.inset(2), night0, 2.2f);
                if (toggled && c.clicked(makeId((int64_t)L.srcLine, id), b.inset(-3), over)) *toggled = L.srcLine;
            }
            c.g.richText(L.text, spans, {x, y, w, 0}, f, col, false, strike);
        }
        y += h + (L.kind == MdKind::H1 || L.kind == MdKind::H2 ? 4 : 1);
    }
    return y - r.y;
}
}  // namespace sc::ui
