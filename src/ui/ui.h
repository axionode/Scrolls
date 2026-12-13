#pragma once
// Immediate-mode UI with retained per-widget state (Finpulse ADR-0018), extended for Scrolls (ADR-0002).
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/date.h"
#include "core/markdown.h"
#include "ui/gfx.h"

namespace sc::ui {

using Id = uint64_t;
Id makeId(std::wstring_view s, Id seed = 0);
Id makeId(int64_t v, Id seed);
inline Id makeId(const char* s, Id seed = 0) {
    Id h = seed ? seed : 1469598103934665603ULL;
    while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211ULL; }
    return h;
}

struct Input {
    float mx = -1e5f, my = -1e5f;
    float downX = -1e5f, downY = -1e5f;  // where the left button last went down
    bool down = false, pressed = false, released = false, rpressed = false, dbl = false;
    float wheel = 0;
    std::wstring chars;
    std::vector<unsigned> keys;
    bool ctrl = false, shift = false, alt = false;
    void clearFrame() {
        pressed = released = rpressed = dbl = false;
        wheel = 0;
        chars.clear();
        keys.clear();
    }
};

enum class Cursor { Arrow, Hand, IBeam, SizeWE, SizeNS, SizeNWSE, SizeAll, No };

struct EditState {
    int caret = 0, anchor = 0;
    float scroll = 0;
    float keepX = -1;
    bool dragging = false;
    std::vector<std::pair<std::wstring, int>> undo, redo;
    double lastEdit = 0;
};

struct DropItem {
    std::wstring text;
    Icon icon = Icon::None;
    Color color{0, 0, 0, 0};
    std::wstring hint;
    bool checked = false;
    std::wstring initials;   // avatar instead of icon
};

struct MenuItem {
    std::wstring text;
    int cmd = 0;
    Icon icon = Icon::None;
    Color color{0, 0, 0, 0};
    std::wstring hint;
    bool separator = false;
    bool checked = false;
    bool disabled = false;
    std::vector<MenuItem> sub;
    static MenuItem sep() { MenuItem m; m.separator = true; return m; }
};

enum class PopupKind { None, List, Calendar, Menu, Multi };

struct Drag {
    Id src = 0;
    int kind = 0;
    int64_t payload = 0;
    int64_t payload2 = 0;
    float grabDX = 0, grabDY = 0;  // pointer offset inside the source rect
    Rect srcRect{};
    float startX = 0, startY = 0;
    bool armed = false, started = false, dropped = false;
    bool copy = false;
};

class Ctx {
public:
    explicit Ctx(Gfx& gfx) : g(gfx) {}
    Gfx& g;
    HWND hwnd = nullptr;
    Input in;
    double time = 0, dt = 0.016;
    Id active = 0, focus = 0, pendingFocus = 0;
    int layer = 0, topLayer = 0, topLayerPrev = 0;
    bool repaint = false;
    bool wantsCaret = false;
    bool textFocused = false;      // a text field has keyboard focus this frame
    Cursor cursor = Cursor::Arrow;
    std::vector<Rect> captionExclusions;
    Drag drag;
    int firstDayOfWeek = 0;

    void beginFrame(double now);
    void endFrame();
    void setLayer(int l) { layer = l; if (l > topLayer) topLayer = l; }
    // Floating layer that does not make lower layers modal; block() keeps clicks from falling through it.
    void overlayLayer(int l) { layer = l; }
    void block(const Rect& r) { blockers_.push_back({r, layer}); }
    bool interactive() const { return layer >= topLayerPrev; }
    bool mouseOver(const Rect& r) const;
    float anim(Id id, float target, float speed = 18.0f);
    void snap(Id id, float v) { anims_[id] = v; }
    bool key(unsigned vk) const;
    bool consumeKey(unsigned vk);
    void consumeMouse() { in.pressed = false; in.released = false; }
    bool clicked(Id id, const Rect& r, bool over);
    bool rightClicked(const Rect& r) const { return in.rpressed && mouseOver(r); }
    void requestFocus(Id id) { pendingFocus = id; }
    void pushClip(const Rect& r);
    void popClip();
    EditState& edit(Id id) { return edits_[id]; }
    void dropEdit(Id id) { edits_.erase(id); }

    // scrolling
    float scrollBegin(Id id, const Rect& view, float contentH);
    void scrollEnd();
    void scrollTo(Id id, float y) { scrollTarget_[id] = y; }
    float scrollOf(Id id) { return scroll_[id]; }

    // popups (drawn last by drawPopups)
    void openList(Id owner, const Rect& anchor, const std::vector<DropItem>& items, int sel, float width = 0);
    void openCalendar(Id owner, const Rect& anchor, Date d, int fdow);
    void openMenu(Id owner, float x, float y, std::vector<MenuItem> items);
    void openMulti(Id owner, const Rect& anchor, std::vector<DropItem> items, bool allowCreate, float width = 0);
    void updateMultiItems(Id owner, std::vector<DropItem> items);
    bool popupOpenFor(Id owner) const { return popupKind_ != PopupKind::None && popupOwner_ == owner; }
    bool popupOpen() const { return popupKind_ != PopupKind::None; }
    bool takeListResult(Id owner, int& sel);
    bool takeDateResult(Id owner, Date& d);
    bool takeMenuResult(Id owner, int& cmd);
    bool takeMultiToggle(Id owner, int& index);
    bool takeMultiCreate(Id owner, std::wstring& text);
    void closePopup() { popupKind_ = PopupKind::None; }
    void drawPopups();

    // tooltips: registered while drawing, shown after a hover delay
    void tooltip(const Rect& r, const std::wstring& text);
    void drawTooltip();

    // drag and drop inside the window (ADR-0002)
    bool dragSource(Id id, const Rect& r, int kind, int64_t payload, bool over, int64_t payload2 = 0);
    bool dragging(int kind) const { return drag.started && drag.kind == kind; }
    bool draggingId(Id id) const { return drag.started && drag.src == id; }
    bool dropReleased(int kind) const { return drag.dropped && drag.kind == kind; }
    void cancelDrag() { drag = Drag{}; }

    std::vector<Id> focusables;

private:
    std::unordered_map<Id, float> anims_;
    std::unordered_map<Id, EditState> edits_;
    std::unordered_map<Id, float> scroll_, scrollTarget_;
    struct ScrollFrame { Id id; Rect view; float contentH; };
    std::vector<ScrollFrame> scrollStack_;
    std::vector<Rect> clips_;
    struct Blocker { Rect r; int layer; };
    std::vector<Blocker> blockers_, blockersPrev_;

    PopupKind popupKind_ = PopupKind::None;
    Id popupOwner_ = 0;
    Rect popupAnchor_{};
    float popupWidth_ = 0;
    std::vector<DropItem> popupItems_;
    std::vector<MenuItem> menuItems_;
    int menuOpenSub_ = -1;
    int popupSel_ = -1;
    bool multiCreate_ = false;
    std::wstring multiSearch_;
    Date popupDate_{}, popupMonth_{};
    int popupFdow_ = 0;
    Id resultOwner_ = 0;
    int listResult_ = -1;
    int menuResult_ = 0;
    int multiToggle_ = -1;
    bool multiCreated_ = false;
    std::wstring multiCreateText_;
    bool dateResult_ = false;
    Date dateValue_{};
    double popupOpenedAt_ = 0;

    Rect tipRect_{};
    std::wstring tipText_, tipPending_;
    Rect tipPendingRect_{};
    double tipSince_ = 0;
};

// ---------------------------------------------------------------- widgets
enum class Btn { Primary, Secondary, Ghost, Danger, Subtle };

bool button(Ctx& c, Id id, const Rect& r, std::wstring_view label, Btn style = Btn::Secondary, Icon icon = Icon::None,
            bool enabled = true);
float buttonWidth(Ctx& c, std::wstring_view label, Icon icon = Icon::None);
bool iconButton(Ctx& c, Id id, const Rect& r, Icon icon, Color fg, bool selected = false, float iconSize = 18,
                Color hoverBg = theme::night3);
bool hoverArea(Ctx& c, Id id, const Rect& r, float radius, Color hoverBg, bool selected = false, Color selectedBg = theme::night3);

struct FieldOpts {
    Font font = Font::Body;
    bool password = false;
    bool digitsOnly = false;
    int maxLen = 300;
    Align align = Align::Left;
    Icon icon = Icon::None;
    bool error = false;
    bool flat = false;   // no background (large inline fields)
    Color textColor = theme::snow1;
};
struct FieldResult {
    bool changed = false;
    bool submitted = false;
    bool focused = false;
    bool blurred = false;  // lost focus this frame
};
FieldResult textField(Ctx& c, Id id, const Rect& r, std::wstring& text, std::wstring_view placeholder, const FieldOpts& o = {});

struct AreaOpts {
    Font font = Font::Body;
    float minH = 40, maxH = 600;
    bool flat = false;
    int maxLen = 200000;
    Color textColor = theme::snow1;
    float pad = 10;
};
struct AreaResult {
    bool changed = false, focused = false, blurred = false, submitted = false;  // submitted: Ctrl+Enter
    float height = 0;
};
// Multi-line editor with word wrap, selection, clipboard, undo, IME (ADR-0002). r.h is ignored: the field grows.
AreaResult textArea(Ctx& c, Id id, const Rect& r, std::wstring& text, std::wstring_view placeholder, const AreaOpts& o = {});
float textAreaHeight(Ctx& c, const std::wstring& text, float width, const AreaOpts& o = {});

bool toggle(Ctx& c, Id id, const Rect& r, bool& value);
bool checkbox(Ctx& c, Id id, const Rect& r, bool& value, std::wstring_view label = L"", Color accent = theme::frost);
int segmented(Ctx& c, Id id, const Rect& r, const std::vector<std::wstring>& items, int sel, Color accent = theme::frost);
bool swatch(Ctx& c, Id id, const Rect& r, Color col, bool selected);
bool dropdown(Ctx& c, Id id, const Rect& r, const std::vector<DropItem>& items, int& sel, std::wstring_view placeholder = L"");
bool dateField(Ctx& c, Id id, const Rect& r, Date& d, int fdow, std::wstring_view placeholder = L"", bool clearable = true);
// Returns horizontal drag delta since press while dragging; dblclick toggles.
bool splitter(Ctx& c, Id id, const Rect& bar, float& value, float minV, float maxV, bool leftSide, bool* dblClicked = nullptr);

// small drawing helpers shared by screens
void card(Ctx& c, const Rect& r, Color bg = theme::night2);
void sectionLabel(Ctx& c, const Rect& r, std::wstring_view text);
void iconBadge(Ctx& c, const Rect& r, Icon icon, Color col, float iconScale = 0.5f);
void avatar(Ctx& c, float cx, float cy, float radius, const std::wstring& initials, Color col);
float avatarStack(Ctx& c, float x, float cy, float radius, const std::vector<std::pair<std::wstring, Color>>& people, int maxShown = 4);
// chip: returns 0 nothing, 1 body clicked, 2 close clicked
int chip(Ctx& c, Id id, const Rect& r, const std::wstring& text, Color dot, Icon icon = Icon::None, bool closable = false, bool selected = false);
float chipWidth(Ctx& c, const std::wstring& text, Icon icon = Icon::None, bool closable = false);
void statusGlyph(Ctx& c, float cx, float cy, float r, int category, Color col);
void effortBars(Ctx& c, float x, float cy, int effort, Color col);
void importanceFlag(Ctx& c, float x, float cy, float h, Color col);

// Markdown-lite rendering (ADR-0009). Returns content height; toggledLine receives a clicked checkbox line.
float drawMarkdown(Ctx& c, Id id, const Rect& r, const std::wstring& src, Color base, int* toggledLine = nullptr,
                   bool measureOnly = false, Font bodyFont = Font::Body);

}  // namespace sc::ui
