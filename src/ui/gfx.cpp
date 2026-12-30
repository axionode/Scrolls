#include "ui/gfx.h"

#include <algorithm>
#include <initializer_list>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace sc::ui {

namespace {

constexpr float kPi = 3.14159265358979f;

D2D1_COLOR_F dcol(Color c) { return {c.r, c.g, c.b, c.a}; }
D2D1_RECT_F drect(const Rect& r) { return {r.x, r.y, r.x + r.w, r.y + r.h}; }
D2D1_MATRIX_3X2_F identity() { return {1, 0, 0, 1, 0, 0}; }
D2D1_MATRIX_3X2_F mulM(const D2D1_MATRIX_3X2_F& a, const D2D1_MATRIX_3X2_F& b) {
    return {a._11 * b._11 + a._12 * b._21,         a._11 * b._12 + a._12 * b._22,
            a._21 * b._11 + a._22 * b._21,         a._21 * b._12 + a._22 * b._22,
            a._31 * b._11 + a._32 * b._21 + b._31, a._31 * b._12 + a._32 * b._22 + b._32};
}

struct FontSpec {
    float size;
    DWRITE_FONT_WEIGHT weight;
    bool display;
    bool tnum;
    float spacing;
    bool mono;
};

const FontSpec kFonts[(int)Font::Count] = {
    {11, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, 0.7f, false},  // Label
    {12, DWRITE_FONT_WEIGHT_NORMAL, false, false, 0, false},        // Caption
    {13, DWRITE_FONT_WEIGHT_NORMAL, false, false, 0, false},        // Small
    {14, DWRITE_FONT_WEIGHT_NORMAL, false, false, 0, false},        // Body
    {14, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, 0, false},     // BodyStrong
    {16, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, 0, false},     // Subtitle
    {22, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, false, 0, false},      // Title
    {19, DWRITE_FONT_WEIGHT_SEMI_BOLD, true, false, 0, false},      // H1
    {16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, 0, false},  // H2
    {14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, false, 0, false},  // H3
    {13, DWRITE_FONT_WEIGHT_NORMAL, false, false, 0, true},         // Mono
    {12, DWRITE_FONT_WEIGHT_NORMAL, false, true, 0, false},         // Num
    {13, DWRITE_FONT_WEIGHT_NORMAL, false, true, 0, false},         // Day
    {13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, true, 0, false},      // DayStrong
    {11, DWRITE_FONT_WEIGHT_NORMAL, false, false, 0, false},        // Tiny
    {30, DWRITE_FONT_WEIGHT_LIGHT, true, false, 0, false},          // Big
    {28, DWRITE_FONT_WEIGHT_LIGHT, true, false, 0, false},          // PinDigit
};

// 24x24 stroke icons. Syntax: SVG absolute M L H V C Q A Z, plus R x y w h r (rounded rect) and O cx cy r (circle).
const char* iconPath(Icon id) {
    switch (id) {
        case Icon::None: return "";
        case Icon::Plus: return "M12 5V19M5 12H19";
        case Icon::Minus: return "M5 12H19";
        case Icon::Close: return "M6.5 6.5L17.5 17.5M17.5 6.5L6.5 17.5";
        case Icon::Check: return "M5 12.5L10 17.5L19 7";
        case Icon::ChevLeft: return "M15 5.5L8.5 12L15 18.5";
        case Icon::ChevRight: return "M9 5.5L15.5 12L9 18.5";
        case Icon::ChevDown: return "M6 9L12 15L18 9";
        case Icon::ChevUp: return "M6 15L12 9L18 15";
        case Icon::ChevsLeft: return "M12 6L6 12L12 18 M18.5 6L12.5 12L18.5 18";
        case Icon::ChevsRight: return "M12 6L18 12L12 18 M5.5 6L11.5 12L5.5 18";
        case Icon::Search: return "O11 11 6.5 M16 16L20 20";
        case Icon::Lock: return "R5 10.5 14 10 2.5 M8 10.5V7.5A4 4 0 0 1 16 7.5V10.5";
        case Icon::Unlock: return "R5 10.5 14 10 2.5 M8 10.5V7.5A4 4 0 0 1 15.6 5.8";
        case Icon::Sliders: return "M4 7H13M17 7H20M4 17H7M11 17H20 O15 7 2 O9 17 2";
        case Icon::Grid: return "R4 4 7 7 1.8 R13 4 7 7 1.8 R4 13 7 7 1.8 R13 13 7 7 1.8";
        case Icon::List: return "M9 6.5H20M9 12H20M9 17.5H20 O4.8 6.5 0.6 O4.8 12 0.6 O4.8 17.5 0.6";
        case Icon::ListOrdered: return "M10.5 6H20.5 M10.5 12H20.5 M10.5 18H20.5 M3.6 5.2L5.4 4V10 M3.6 10H7.2 M3.6 15.4C3.6 14.4 4.4 13.8 5.4 13.8C6.4 13.8 7.2 14.4 7.2 15.3C7.2 16.5 5.8 17.4 3.6 20H7.4";
        case Icon::Image: return "R3.5 5 17 14 2 M3.5 16.5L8.5 11.5L12.5 15.5L15 13L20.5 18 O15.5 9 1.6";
        case Icon::Stamp: return "M9.5 4.5H14.5V9.5L17 13H7L9.5 9.5Z M5 15.5H19V18H5Z M7 20.5H17";
        case Icon::Anchor: return "O12 5.5 2 M12 7.5V20 M8 11H16 M5 14C5 18 8 20 12 20C16 20 19 18 19 14";
        case Icon::Layers: return "M12 4L20.5 8.5L12 13L3.5 8.5Z M3.5 12.5L12 17L20.5 12.5 M3.5 16.5L12 21L20.5 16.5";
        case Icon::HeaderFooter: return "R4.5 3 15 18 1.5 M7.5 6.5H16.5 M7.5 17.5H16.5 M7.5 10.5H16.5 M7.5 13.5H13";
        case Icon::Tag: return "M3.5 12.4V5A1.5 1.5 0 0 1 5 3.5H12.4L20.3 11.4A1.6 1.6 0 0 1 20.3 13.6L13.6 20.3A1.6 1.6 0 0 1 11.4 20.3Z O8.2 8.2 1.4";
        case Icon::Calendar: return "R4 5 16 15 2.5 M4 10H20 M8.5 3V7 M15.5 3V7";
        case Icon::Trash: return "M4 7H20 M9.5 7V4.5H14.5V7 M6.5 7L7.4 19.2A1.5 1.5 0 0 0 8.9 20.5H15.1A1.5 1.5 0 0 0 16.6 19.2L17.5 7 M10 11V16.5 M14 11V16.5";
        case Icon::Pencil: return "M4 20L4.6 16.4L15.8 5.2A2.1 2.1 0 0 1 18.8 8.2L7.6 19.4Z M13.8 7.2L16.8 10.2";
        case Icon::Eye: return "M2.5 12C5 7.2 8.4 5 12 5C15.6 5 19 7.2 21.5 12C19 16.8 15.6 19 12 19C8.4 19 5 16.8 2.5 12Z O12 12 3";
        case Icon::EyeOff: return "M2.5 12C5 7.2 8.4 5 12 5C15.6 5 19 7.2 21.5 12C19 16.8 15.6 19 12 19C8.4 19 5 16.8 2.5 12Z O12 12 3 M4 4L20 20";
        case Icon::Upload: return "M12 15V4 M7.5 8.5L12 4L16.5 8.5 M4 14.5V18.5A1.5 1.5 0 0 0 5.5 20H18.5A1.5 1.5 0 0 0 20 18.5V14.5";
        case Icon::Download: return "M12 4V15 M7.5 10.5L12 15L16.5 10.5 M4 14.5V18.5A1.5 1.5 0 0 0 5.5 20H18.5A1.5 1.5 0 0 0 20 18.5V14.5";
        case Icon::ArrowUp: return "M12 19V5M6 11L12 5L18 11";
        case Icon::ArrowDown: return "M12 5V19M6 13L12 19L18 13";
        case Icon::ArrowLeft: return "M19 12H5M11 6L5 12L11 18";
        case Icon::ArrowRight: return "M5 12H19M13 6L19 12L13 18";
        case Icon::Dots: return "O6 12 1 O12 12 1 O18 12 1";
        case Icon::WinMin: return "M6.5 12H17.5";
        case Icon::WinMax: return "R6.5 6.5 11 11 1.5";
        case Icon::WinRestore: return "R6.5 9 8.5 8.5 1.2 M9.5 6.5H16A1.5 1.5 0 0 1 17.5 8V14.5";
        case Icon::WinClose: return "M7 7L17 17M17 7L7 17";
        case Icon::Shield: return "M12 3L19 6V11.5C19 16 16 19.4 12 21C8 19.4 5 16 5 11.5V6Z";
        case Icon::Info: return "O12 12 9 M12 11V16.5 O12 7.8 0.4";
        case Icon::Folder: return "M3 6.5A1.5 1.5 0 0 1 4.5 5H9.5L11.5 7H19.5A1.5 1.5 0 0 1 21 8.5V17.5A1.5 1.5 0 0 1 19.5 19H4.5A1.5 1.5 0 0 1 3 17.5Z";
        case Icon::Key: return "O8 15.5 4.5 M11.2 12.3L20 3.5 M16 7.5L18.5 10 M14 9.5L16 11.5";
        case Icon::Clock: return "O12 12 9 M12 7V12L15.5 14";
        case Icon::Archive: return "R3 4 18 5 1.2 M5 9V18.5A1.5 1.5 0 0 0 6.5 20H17.5A1.5 1.5 0 0 0 19 18.5V9 M10 13H14";
        case Icon::Monitor: return "R3 4 18 12 1.5 M8 20H16 M12 16V20";
        case Icon::Note: return "M5.5 4H18.5A1.5 1.5 0 0 1 20 5.5V14L14 20H5.5A1.5 1.5 0 0 1 4 18.5V5.5A1.5 1.5 0 0 1 5.5 4Z M14 20V15.5A1.5 1.5 0 0 1 15.5 14H20 M8 9H16 M8 12.5H12.5";
        case Icon::Flag: return "M5.5 21V4 M5.5 4.5H17.5L15 8.75L17.5 13H5.5";
        case Icon::Diamond: return "M12 3.5L20.5 12L12 20.5L3.5 12Z";
        case Icon::Link: return "M10 14A4 4 0 0 0 15.7 14L18.5 11.2A4 4 0 0 0 12.8 5.5L11.5 6.8 M14 10A4 4 0 0 0 8.3 10L5.5 12.8A4 4 0 0 0 11.2 18.5L12.5 17.2";
        case Icon::History: return "M4 12A8 8 0 1 0 6.5 6.2 M4 4V8H8 M12 8V12L15 14";
        case Icon::Filter: return "M4 5H20L14 12.5V19L10 20.5V12.5Z";
        case Icon::Grip: return "O9 6.5 1 O15 6.5 1 O9 12 1 O15 12 1 O9 17.5 1 O15 17.5 1";
        case Icon::Resize: return "M20 13L13 20 M20 7.5L7.5 20 M20 18.5L18.5 20";
        case Icon::Approve: return "M12 3L19 6V11.5C19 16 16 19.4 12 21C8 19.4 5 16 5 11.5V6Z M8.8 12.2L11.1 14.5L15.4 10";
        case Icon::Return: return "M9 14.5L4.5 10L9 5.5 M4.5 10H14.5A5 5 0 0 1 14.5 20H11";
        case Icon::Pin: return "M9 3.5H15 M10 3.5V9.5L7 13.5H17L14 9.5V3.5 M12 13.5V20.5";
        case Icon::Columns: return "R4 4 16 16 2 M10 4V20 M15 4V20";
        case Icon::Checklist: return "M4 6.5L5.5 8L8 5.5 M11 7H20 M4 12.5L5.5 14L8 11.5 M11 13H20 M11 18.5H20 O5.9 18.5 1.2";
        case Icon::Plan: return "M4 20H9V15H14V10H19V4";
        case Icon::FileMd: return "M6 3H14L19 8V21H6Z M14 3V8H19 M8.5 17V12.5L10.25 14.5L12 12.5V17 M14.5 12.5V17 M13.2 15.7L14.5 17L15.8 15.7";
        case Icon::Graph: return "O6 7 2.3 O18 6 2.3 O12 18 2.3 M7.6 9L10.8 15.9 M16.6 7.9L13.3 16 M8.3 6.8L15.7 6.2";
        case Icon::Inbox: return "M3.5 13.5L6 5H18L20.5 13.5V19H3.5Z M3.5 13.5H8.5L10 16H14L15.5 13.5H20.5";
        case Icon::Copy: return "R8.5 8.5 11.5 11.5 2 M15.5 8.5V6A1.5 1.5 0 0 0 14 4.5H6A1.5 1.5 0 0 0 4.5 6V14A1.5 1.5 0 0 0 6 15.5H8.5";
        case Icon::Repeat: return "M17 2.5L20.5 6L17 9.5 M3.5 11.5V10A4 4 0 0 1 7.5 6H20.5 M7 21.5L3.5 18L7 14.5 M20.5 12.5V14A4 4 0 0 1 16.5 18H3.5";
        case Icon::Star: return "M12 3L14.7 8.6L20.8 9.4L16.3 13.6L17.5 19.7L12 16.7L6.5 19.7L7.7 13.6L3.2 9.4L9.3 8.6Z";
        case Icon::Users: return "O9 8 3.5 M2.5 20C2.5 16.5 5.5 14 9 14C12.5 14 15.5 16.5 15.5 20 M15.5 4.6A3.5 3.5 0 0 1 15.5 11.4 M18 14.3C20 15 21.5 17 21.5 20";
        case Icon::User: return "O12 8 4 M4.5 20.5C4.5 16.5 8 14 12 14C16 14 19.5 16.5 19.5 20.5";
        case Icon::Home: return "M4 10.5L12 4L20 10.5V19A1 1 0 0 1 19 20H5A1 1 0 0 1 4 19Z M9.5 20V14H14.5V20";
        case Icon::Target: return "O12 12 8.5 O12 12 5 O12 12 1.5";
        case Icon::Briefcase: return "R3 7 18 13 2 M8.5 7V5.5A1.5 1.5 0 0 1 10 4H14A1.5 1.5 0 0 1 15.5 5.5V7 M3 12.5H21";
        case Icon::Building: return "M4 21V5A1 1 0 0 1 5 4H13A1 1 0 0 1 14 5V21 M14 10H19A1 1 0 0 1 20 11V21 M2.5 21H21.5 M7.5 8H10.5 M7.5 12H10.5 M7.5 16H10.5";
        case Icon::Hammer: return "M13 3.5L20.5 11L18 13.5L15.5 11L6 20.5A1.8 1.8 0 0 1 3.5 18L13 8.5L10.5 6Z";
        case Icon::Truck: return "M2.5 6.5H14.5V17H2.5Z M14.5 10H18.5L21.5 13.5V17H14.5 O6.5 17.5 1.8 O17.5 17.5 1.8";
        case Icon::Laptop: return "R4.5 5 15 10.5 1.5 M2.5 19H21.5";
        case Icon::Heart: return "M12 20C5.5 15.6 3 12.2 3 8.8A4.5 4.5 0 0 1 12 6.8A4.5 4.5 0 0 1 21 8.8C21 12.2 18.5 15.6 12 20Z";
        case Icon::Book: return "M12 6.5C10 5 7 4.5 3.5 5V18.5C7 18 10 18.5 12 20C14 18.5 17 18 20.5 18.5V5C17 4.5 14 5 12 6.5Z M12 6.5V20";
        case Icon::Globe: return "O12 12 9 M3 12H21 M12 3C9.5 6 8.5 9 8.5 12C8.5 15 9.5 18 12 21C14.5 18 15.5 15 15.5 12C15.5 9 14.5 6 12 3Z";
        case Icon::Megaphone: return "M3.5 10V14H7L15 18.5V5.5L7 10Z M7 14L8.5 19.5H11 M18.5 9.5A3 3 0 0 1 18.5 14.5";
        case Icon::Film: return "R3 4 18 16 2 M7.5 4V20 M16.5 4V20 M3 9H7.5 M3 15H7.5 M16.5 9H21 M16.5 15H21";
        case Icon::Music: return "M9 18V5L20 3V16 O6.5 18 2.5 O17.5 16 2.5";
        case Icon::Leaf: return "M5 19C5 10 10 5 20 4C19.5 14 14 19 5 19Z M5 19L13 11";
        case Icon::Sparkle: return "M12 3L13.8 10.2L21 12L13.8 13.8L12 21L10.2 13.8L3 12L10.2 10.2Z";
        case Icon::Coins: return "O9 9 5.5 M15.96 9.58A5.5 5.5 0 1 1 9.58 14.05";
        case Icon::Cart: return "M3 4H5.5L8 15.5H18L20.5 8H6.6 O9.5 19.5 1.3 O17 19.5 1.3";
        case Icon::Plane: return "M21 3L3 10.5L10 13.5L13.5 21Z M10 13.5L21 3";
        case Icon::Wrench: return "M15 3.5A5 5 0 0 0 10.2 10.3L3.8 16.7A2.1 2.1 0 0 0 7.3 20.2L13.7 13.8A5 5 0 0 0 20.5 9L17 10.5L13.5 7Z";
        case Icon::Box: return "M12 3L20.5 7.5V16.5L12 21L3.5 16.5V7.5Z M3.5 7.5L12 12L20.5 7.5 M12 12V21";
        case Icon::Phone: return "R7 2.5 10 19 2.2 M11 18.5H13";
        case Icon::Bolt: return "M13 2.5L5 13.5H11.5L10.5 21.5L19 10H12.5Z";
        case Icon::Camera: return "M3.5 8.5A1.5 1.5 0 0 1 5 7H7.5L9 5H15L16.5 7H19A1.5 1.5 0 0 1 20.5 8.5V18A1.5 1.5 0 0 1 19 19.5H5A1.5 1.5 0 0 1 3.5 18Z O12 13 3.5";
        case Icon::Pulse: return "M2.5 12H7L9.5 6.5L14 17.5L16.5 12H21.5";
        case Icon::Feather: return "M20 4C12 4 6 9 5.5 18.5L4 20.5 M5.5 18.5C12 18 17 14 20 4 M9 15H14";
        case Icon::Count: return "";
    }
    return "";
}

struct PathParser {
    const char* p;
    ID2D1GeometrySink* sink;
    bool open = false;
    float cx = 0, cy = 0;

    void skip() { while (*p == ' ' || *p == ',') ++p; }
    bool num(float& v) {
        skip();
        if (!*p || ((*p < '0' || *p > '9') && *p != '-' && *p != '.')) return false;
        char* end = nullptr;
        v = std::strtof(p, &end);
        p = end;
        return true;
    }
    void endFig(bool closed) {
        if (open) sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        open = false;
    }
    void begin(float x, float y) {
        endFig(false);
        sink->BeginFigure({x, y}, D2D1_FIGURE_BEGIN_HOLLOW);
        open = true;
        cx = x; cy = y;
    }
    void arcTo(float rx, float ry, float rot, bool large, bool sweep, float x, float y) {
        D2D1_ARC_SEGMENT a{{x, y}, {rx, ry}, rot, sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                           large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL};
        sink->AddArc(a);
        cx = x; cy = y;
    }
    void lineTo(float x, float y) { sink->AddLine({x, y}); cx = x; cy = y; }

    void run() {
        char cmd = 0;
        for (;;) {
            skip();
            if (!*p) break;
            if ((*p >= 'A' && *p <= 'Z')) cmd = *p++;
            float a, b, c, d, e, f, g;
            switch (cmd) {
                case 'M': if (!num(a) || !num(b)) return; begin(a, b); cmd = 'L'; break;
                case 'L': if (!num(a) || !num(b)) return; lineTo(a, b); break;
                case 'H': if (!num(a)) return; lineTo(a, cy); break;
                case 'V': if (!num(a)) return; lineTo(cx, a); break;
                case 'C':
                    if (!num(a) || !num(b) || !num(c) || !num(d) || !num(e) || !num(f)) return;
                    sink->AddBezier({{a, b}, {c, d}, {e, f}});
                    cx = e; cy = f;
                    break;
                case 'Q':
                    if (!num(a) || !num(b) || !num(c) || !num(d)) return;
                    sink->AddQuadraticBezier({{a, b}, {c, d}});
                    cx = c; cy = d;
                    break;
                case 'A':
                    if (!num(a) || !num(b) || !num(c) || !num(d) || !num(e) || !num(f) || !num(g)) return;
                    arcTo(a, b, c, d != 0, e != 0, f, g);
                    break;
                case 'Z': endFig(true); cmd = 0; break;
                case 'R': {
                    if (!num(a) || !num(b) || !num(c) || !num(d) || !num(e)) return;
                    float x = a, y = b, w = c, h = d, r = e;
                    begin(x + r, y);
                    lineTo(x + w - r, y);
                    arcTo(r, r, 0, false, true, x + w, y + r);
                    lineTo(x + w, y + h - r);
                    arcTo(r, r, 0, false, true, x + w - r, y + h);
                    lineTo(x + r, y + h);
                    arcTo(r, r, 0, false, true, x, y + h - r);
                    lineTo(x, y + r);
                    arcTo(r, r, 0, false, true, x + r, y);
                    endFig(true);
                    break;
                }
                case 'O': {
                    if (!num(a) || !num(b) || !num(c)) return;
                    begin(a - c, b);
                    arcTo(c, c, 0, false, true, a + c, b);
                    arcTo(c, c, 0, false, true, a - c, b);
                    endFig(true);
                    break;
                }
                default: return;
            }
        }
        endFig(false);
    }
};

}  // namespace

// ---------------------------------------------------------------- lifecycle

bool Gfx::init(HWND hwnd) {
    hwnd_ = hwnd;
    D2D1_FACTORY_OPTIONS fo{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo,
                                 reinterpret_cast<void**>(factory_.GetAddressOf()))))
        return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory1),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
        return false;
    D2D1_STROKE_STYLE_PROPERTIES sp{D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                    D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f};
    factory_->CreateStrokeStyle(&sp, nullptr, 0, &roundStroke_);
    D2D1_STROKE_STYLE_PROPERTIES fp{D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                    D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f};
    factory_->CreateStrokeStyle(&fp, nullptr, 0, &flatStroke_);
    D2D1_STROKE_STYLE_PROPERTIES dp{D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                    D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f};
    float dashes[] = {2.5f, 2.5f};
    factory_->CreateStrokeStyle(&dp, dashes, 2, &dashStroke_);
    createFormats();
    RECT rc;
    GetClientRect(hwnd_, &rc);
    w_ = (UINT)std::max<LONG>(1, rc.right - rc.left);
    h_ = (UINT)std::max<LONG>(1, rc.bottom - rc.top);
    return createDevice();
}

void Gfx::shutdown() {
    releaseDevice();
    layouts_.clear();
    richLayouts_.clear();
}

void Gfx::createFormats() {
    ComPtr<IDWriteFontCollection> sys;
    dwrite_->GetSystemFontCollection(&sys);
    auto has = [&](const wchar_t* name) {
        UINT32 idx;
        BOOL exists = FALSE;
        return sys && SUCCEEDED(sys->FindFamilyName(name, &idx, &exists)) && exists;
    };
    // Segoe UI ships with every Windows 10/11; the rest only matters on unusual systems (Wine, stripped images)
    auto pick = [&](std::initializer_list<const wchar_t*> names) -> std::wstring {
        for (const wchar_t* n : names) if (has(n)) return n;
        return *names.begin();
    };
    std::wstring text = pick({L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma", L"Arial", L"DejaVu Sans", L"Noto Sans", L"Liberation Sans"});
    std::wstring display = pick({L"Segoe UI Variable Display", L"Segoe UI", L"Tahoma", L"Arial", L"DejaVu Sans", L"Noto Sans", L"Liberation Sans"});
    monoFamily_ = pick({L"Cascadia Mono", L"Consolas", L"Courier New", L"DejaVu Sans Mono", L"Liberation Mono"});
    dwrite_->CreateTypography(&tnum_);
    if (tnum_) tnum_->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    for (int i = 0; i < (int)Font::Count; ++i) {
        const FontSpec& s = kFonts[i];
        const std::wstring& fam = s.mono ? monoFamily_ : (s.display ? display : text);
        dwrite_->CreateTextFormat(fam.c_str(), nullptr, s.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, s.size, L"", &formats_[i]);
        if (formats_[i]) {
            formats_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            dwrite_->CreateEllipsisTrimmingSign(formats_[i].Get(), &ellipsis_[i]);
        }
        dwrite_->CreateTextFormat(fam.c_str(), nullptr, s.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, s.size, L"", &wrapFormats_[i]);
        if (wrapFormats_[i]) {
            wrapFormats_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            wrapFormats_[i]->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, s.size * 1.42f, s.size * 1.1f);
        }
    }
}

bool Gfx::createDevice() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                  D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_1};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 6, D3D11_SDK_VERSION,
                                   &d3d_, nullptr, nullptr);
    if (hr == E_INVALIDARG)
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels + 1, 5, D3D11_SDK_VERSION,
                               &d3d_, nullptr, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels + 1, 5, D3D11_SDK_VERSION, &d3d_,
                               nullptr, nullptr);
    if (FAILED(hr)) return false;
    ComPtr<IDXGIDevice> dxgiDev;
    d3d_.As(&dxgiDev);
    ComPtr<IDXGIAdapter> adapter;
    dxgiDev->GetAdapter(&adapter);
    ComPtr<IDXGIFactory2> fac;
    adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(fac.GetAddressOf()));
    if (!fac) return false;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = w_;
    sd.Height = h_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.Scaling = DXGI_SCALING_NONE;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    hr = fac->CreateSwapChainForHwnd(d3d_.Get(), hwnd_, &sd, nullptr, nullptr, &swap_);
    if (FAILED(hr)) {
        sd.Scaling = DXGI_SCALING_STRETCH;
        hr = fac->CreateSwapChainForHwnd(d3d_.Get(), hwnd_, &sd, nullptr, nullptr, &swap_);
    }
    if (FAILED(hr)) return false;
    fac->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    if (FAILED(factory_->CreateDevice(dxgiDev.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    ++generation_;
    dc_->CreateSolidColorBrush({1, 1, 1, 1}, &brush_);
    return createTarget();
}

bool Gfx::createTarget() {
    ComPtr<IDXGISurface> surface;
    if (FAILED(swap_->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(surface.GetAddressOf())))) return false;
    D2D1_BITMAP_PROPERTIES1 bp{};
    bp.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE};
    bp.dpiX = dpi_;
    bp.dpiY = dpi_;
    bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &target_))) return false;
    dc_->SetTarget(target_.Get());
    dc_->SetDpi(dpi_, dpi_);
    return true;
}

void Gfx::releaseDevice() {
    layerDepth_ = 0;
    drawing_ = false;
    if (dc_) dc_->SetTarget(nullptr);
    target_.Reset();
    brush_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    swap_.Reset();
    d3d_.Reset();
}

void Gfx::resize() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    UINT w = (UINT)std::max<LONG>(1, rc.right - rc.left), h = (UINT)std::max<LONG>(1, rc.bottom - rc.top);
    if (w == w_ && h == h_) return;
    w_ = w;
    h_ = h;
    if (!swap_) return;
    dc_->SetTarget(nullptr);
    target_.Reset();
    if (FAILED(swap_->ResizeBuffers(0, w_, h_, DXGI_FORMAT_UNKNOWN, 0))) { releaseDevice(); return; }
    createTarget();
}

void Gfx::setDpi(float dpi) {
    if (dpi == dpi_) return;
    dpi_ = dpi;
    if (dc_) {
        dc_->SetTarget(nullptr);
        target_.Reset();
        createTarget();
    }
}

bool Gfx::begin(Color clear) {
    if (!dc_ && !createDevice()) return false;
    if (!target_ && !createTarget()) return false;
    dc_->BeginDraw();
    drawing_ = true;
    transforms_.clear();
    dc_->SetTransform(identity());
    dc_->Clear(dcol(clear));
    if (layouts_.size() > 4000) layouts_.clear();
    if (richLayouts_.size() > 1500) richLayouts_.clear();
    return true;
}

void Gfx::end() {
    if (!drawing_) return;
    while (layerDepth_ > 0) popOpacity();
    drawing_ = false;
    HRESULT hr = dc_->EndDraw();
    if (hr == (HRESULT)D2DERR_RECREATE_TARGET) { releaseDevice(); return; }
    hr = swap_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) releaseDevice();
}

// ---------------------------------------------------------------- primitives

ID2D1SolidColorBrush* Gfx::brush(Color c) {
    brush_->SetColor(dcol(c));
    return brush_.Get();
}

void Gfx::fill(const Rect& r, Color c) { dc_->FillRectangle(drect(r), brush(c)); }

void Gfx::fillRound(const Rect& r, float radius, Color c) {
    if (radius <= 0) { fill(r, c); return; }
    dc_->FillRoundedRectangle({drect(r), radius, radius}, brush(c));
}

void Gfx::strokeRound(const Rect& r, float radius, Color c, float width) {
    Rect q = r.inset(width * 0.5f);
    dc_->DrawRoundedRectangle({drect(q), radius, radius}, brush(c), width);
}

void Gfx::gradientRound(const Rect& r, float radius, Color top, Color bottom) {
    D2D1_GRADIENT_STOP stops[2] = {{0, dcol(top)}, {1, dcol(bottom)}};
    ComPtr<ID2D1GradientStopCollection> col;
    dc_->CreateGradientStopCollection(stops, 2, &col);
    ComPtr<ID2D1LinearGradientBrush> lg;
    dc_->CreateLinearGradientBrush({{r.x, r.y}, {r.x, r.b()}}, col.Get(), &lg);
    if (lg) dc_->FillRoundedRectangle({drect(r), radius, radius}, lg.Get());
}

void Gfx::line(float x1, float y1, float x2, float y2, Color c, float width) {
    dc_->DrawLine({x1, y1}, {x2, y2}, brush(c), width, roundStroke_.Get());
}

void Gfx::rule(float x1, float y1, float x2, float y2, Color c, float width, int kind, bool snap) {
    bool horiz = std::fabs(y2 - y1) <= std::fabs(x2 - x1);
    D2D1_MATRIX_3X2_F m;
    dc_->GetTransform(&m);
    float s = dpi_ / 96.0f;
    // a: along the rule, p: across it; device = local * k + o
    float ka = (horiz ? m._11 : m._22) * s, oa = (horiz ? m._31 : m._32) * s;
    float kp = (horiz ? m._22 : m._11) * s, op = (horiz ? m._32 : m._31) * s;
    if (!snap || ka <= 0 || kp <= 0 || m._12 != 0 || m._21 != 0) { snap = false; ka = kp = 1; oa = op = 0; }
    float a0 = (horiz ? std::min(x1, x2) : std::min(y1, y2)) * ka + oa;
    float a1 = (horiz ? std::max(x1, x2) : std::max(y1, y2)) * ka + oa;
    float pos = (horiz ? y1 : x1) * kp + op;
    float t = width * kp;                       // one line
    if (snap) t = std::max(1.0f, std::round(t));
    float total = kind == 1 ? 3 * t : t;        // double: a line, a gap and a line
    float p0 = pos - total / 2, e0 = a0 - total / 2, e1 = a1 - total / 2;   // square ends: corners close
    if (snap) { p0 = std::round(p0); e0 = std::round(e0); e1 = std::round(e1); }
    e1 += total;
    ID2D1SolidColorBrush* br = brush(c);
    D2D1_ANTIALIAS_MODE aa = dc_->GetAntialiasMode();
    if (snap) dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    auto put = [&](float s0, float s1, float q0, float q1) {
        s0 = (s0 - oa) / ka; s1 = (s1 - oa) / ka; q0 = (q0 - op) / kp; q1 = (q1 - op) / kp;
        if (horiz) dc_->FillRectangle({s0, q0, s1, q1}, br);
        else dc_->FillRectangle({q0, s0, q1, s1}, br);
    };
    auto strip = [&](float q0) {
        if (kind == 2 || kind == 3) {
            float on = kind == 2 ? std::max(3 * t, snap ? 3.0f : 2.0f) : t, off = kind == 2 ? std::max(2 * t, snap ? 2.0f : 1.5f) : std::max(t, snap ? 1.0f : 0.75f);
            for (float a = e0; a < e1; a += on + off) put(a, std::min(a + on, e1), q0, q0 + t);
        } else {
            put(e0, e1, q0, q0 + t);
        }
    };
    strip(p0);
    if (kind == 1) strip(p0 + 2 * t);
    if (snap) dc_->SetAntialiasMode(aa);
}

float Gfx::pixel() const {
    D2D1_MATRIX_3X2_F m;
    dc_->GetTransform(&m);
    float k = m._11 * dpi_ / 96.0f;
    return k > 0 ? 1.0f / k : 1.0f;
}

Rect Gfx::ruleBox(const Rect& r, float add) const {
    D2D1_MATRIX_3X2_F m;
    dc_->GetTransform(&m);
    float s = dpi_ / 96.0f;
    float kx = m._11 * s, ky = m._22 * s, ox = m._31 * s, oy = m._32 * s;
    if (kx <= 0 || ky <= 0 || m._12 != 0 || m._21 != 0) return r;
    // the same rounding as a one pixel rule: round(position - half a pixel)
    auto at = [&](float v, float k, float o) { return (std::round(v * k + o - 0.5f) + add - o) / k; };
    float x0 = at(r.x, kx, ox), x1 = at(r.r(), kx, ox), y0 = at(r.y, ky, oy), y1 = at(r.b(), ky, oy);
    return {x0, y0, x1 - x0, y1 - y0};
}

Rect Gfx::snapped(const Rect& r) const {
    D2D1_MATRIX_3X2_F m;
    dc_->GetTransform(&m);
    float s = dpi_ / 96.0f;
    float kx = m._11 * s, ky = m._22 * s, ox = m._31 * s, oy = m._32 * s;
    if (kx <= 0 || ky <= 0 || m._12 != 0 || m._21 != 0) return r;
    float x0 = (std::round(r.x * kx + ox) - ox) / kx, x1 = (std::round(r.r() * kx + ox) - ox) / kx;
    float y0 = (std::round(r.y * ky + oy) - oy) / ky, y1 = (std::round(r.b() * ky + oy) - oy) / ky;
    return {x0, y0, x1 - x0, y1 - y0};
}

void Gfx::circle(float cx, float cy, float radius, Color c) {
    dc_->FillEllipse({{cx, cy}, radius, radius}, brush(c));
}

void Gfx::ring(float cx, float cy, float radius, Color c, float width) {
    dc_->DrawEllipse({{cx, cy}, radius, radius}, brush(c), width);
}

void Gfx::arc(float cx, float cy, float radius, float a0, float a1, Color c, float width, bool roundCaps) {
    if (a1 - a0 <= 0.0005f) return;
    if (a1 - a0 >= 2 * kPi - 0.0005f) { ring(cx, cy, radius, c, width); return; }
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure({cx + radius * std::sin(a0), cy - radius * std::cos(a0)}, D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc({{cx + radius * std::sin(a1), cy - radius * std::cos(a1)}, {radius, radius}, 0,
               D2D1_SWEEP_DIRECTION_CLOCKWISE, (a1 - a0) > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    dc_->DrawGeometry(g.Get(), brush(c), width, roundCaps ? roundStroke_.Get() : flatStroke_.Get());
}

void Gfx::polyline(const std::vector<Pt>& pts, Color c, float width) {
    if (pts.size() < 2) return;
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure({pts[0].x, pts[0].y}, D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < pts.size(); ++i) s->AddLine({pts[i].x, pts[i].y});
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    dc_->DrawGeometry(g.Get(), brush(c), width, roundStroke_.Get());
}

void Gfx::area(const std::vector<Pt>& pts, float baseY, Color top, Color bottom) {
    if (pts.size() < 2) return;
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure({pts[0].x, baseY}, D2D1_FIGURE_BEGIN_FILLED);
    float minY = baseY;
    for (auto& p : pts) { s->AddLine({p.x, p.y}); minY = std::min(minY, p.y); }
    s->AddLine({pts.back().x, baseY});
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    D2D1_GRADIENT_STOP stops[2] = {{0, dcol(top)}, {1, dcol(bottom)}};
    ComPtr<ID2D1GradientStopCollection> col;
    dc_->CreateGradientStopCollection(stops, 2, &col);
    ComPtr<ID2D1LinearGradientBrush> lg;
    dc_->CreateLinearGradientBrush({{0, minY}, {0, baseY}}, col.Get(), &lg);
    if (lg) dc_->FillGeometry(g.Get(), lg.Get());
}

void Gfx::shadow(const Rect& r, float radius, float spread, float alpha) {
    const int n = 10;
    for (int i = n; i >= 1; --i) {
        float t = (float)i / n;
        float grow = spread * t;
        float a = alpha * (1 - t) * (1 - t) * 0.35f;
        Rect q{r.x - grow, r.y - grow * 0.6f, r.w + grow * 2, r.h + grow * 2};
        fillRound(q, radius + grow, Color{0, 0, 0, a});
    }
}

// ---------------------------------------------------------------- text

IDWriteTextLayout* Gfx::layout(std::wstring_view s, Font f, float maxW, bool wrap, Align a, bool ellipsis) {
    std::wstring key;
    key.reserve(s.size() + 16);
    key += wchar_t('A' + (int)f);
    key += wchar_t('0' + (wrap ? 1 : 0) + (ellipsis ? 2 : 0) + (int)a * 4);
    key += std::to_wstring((int)(maxW * 4));
    key += L'|';
    key += s;
    auto it = layouts_.find(key);
    if (it != layouts_.end()) return it->second.Get();
    ComPtr<IDWriteTextLayout> l;
    IDWriteTextFormat* fmt = formats_[(int)f].Get();
    if (!fmt) return nullptr;
    if (FAILED(dwrite_->CreateTextLayout(s.data(), (UINT32)s.size(), fmt, std::max(1.0f, maxW), 10000.0f, &l))) return nullptr;
    DWRITE_TEXT_RANGE all{0, (UINT32)s.size()};
    l->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    l->SetTextAlignment(a == Align::Left ? DWRITE_TEXT_ALIGNMENT_LEADING
                                         : (a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING));
    if (ellipsis && !wrap) {
        DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        l->SetTrimming(&tr, ellipsis_[(int)f].Get());
    }
    if (kFonts[(int)f].tnum && tnum_) l->SetTypography(tnum_.Get(), all);
    if (kFonts[(int)f].spacing > 0) {
        ComPtr<IDWriteTextLayout1> l1;
        if (SUCCEEDED(l.As(&l1))) l1->SetCharacterSpacing(0, kFonts[(int)f].spacing, 0, all);
    }
    IDWriteTextLayout* raw = l.Get();
    layouts_.emplace(std::move(key), std::move(l));
    return raw;
}

void Gfx::text(std::wstring_view s, const Rect& r, Font f, Color c, Align a, bool ellipsis) {
    if (s.empty() || r.w <= 0) return;
    IDWriteTextLayout* l = layout(s, f, r.w, false, a, ellipsis);
    if (!l) return;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    float y = r.y + (r.h - m.height) * 0.5f;
    dc_->DrawTextLayout({r.x, std::round(y * scale()) / scale()}, l, brush(c), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void Gfx::textWrapped(std::wstring_view s, const Rect& r, Font f, Color c, Align a) {
    if (s.empty() || r.w <= 0) return;
    IDWriteTextLayout* l = layout(s, f, r.w, true, a, false);
    if (l) dc_->DrawTextLayout({r.x, r.y}, l, brush(c), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

float Gfx::measure(std::wstring_view s, Font f) {
    if (s.empty()) return 0;
    IDWriteTextLayout* l = layout(s, f, 10000, false, Align::Left, false);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

float Gfx::wrappedHeight(std::wstring_view s, Font f, float width) {
    if (s.empty()) return 0;
    IDWriteTextLayout* l = layout(s, f, width, true, Align::Left, false);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.height;
}

float Gfx::lineHeight(Font f) {
    IDWriteTextLayout* l = layout(L"Hg", f, 1000, false, Align::Left, false);
    if (!l) return kFonts[(int)f].size * 1.3f;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.height;
}

float Gfx::baseline(Font f) {
    IDWriteTextLayout* l = layout(L"Hg", f, 1000, false, Align::Left, false);
    if (!l) return kFonts[(int)f].size;
    DWRITE_LINE_METRICS lm{};
    UINT32 n = 0;
    l->GetLineMetrics(&lm, 1, &n);
    return lm.baseline;
}

int Gfx::hitTest(std::wstring_view s, Font f, float x) {
    if (s.empty()) return 0;
    IDWriteTextLayout* l = layout(s, f, 10000, false, Align::Left, false);
    if (!l) return 0;
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS hm{};
    l->HitTestPoint(x, 1, &trailing, &inside, &hm);
    int idx = (int)hm.textPosition + (trailing ? (int)hm.length : 0);
    return std::clamp(idx, 0, (int)s.size());
}

float Gfx::caretX(std::wstring_view s, Font f, int index) {
    if (s.empty() || index <= 0) return 0;
    IDWriteTextLayout* l = layout(s, f, 10000, false, Align::Left, false);
    if (!l) return 0;
    float px = 0, py = 0;
    DWRITE_HIT_TEST_METRICS hm{};
    l->HitTestTextPosition((UINT32)std::min<int>(index, (int)s.size()), FALSE, &px, &py, &hm);
    return px;
}

// ---------------------------------------------------------------- icons

ID2D1PathGeometry* Gfx::iconGeometry(Icon id) {
    int i = (int)id;
    if (i <= 0 || i >= (int)Icon::Count) return nullptr;
    if (!icons_[i]) {
        ComPtr<ID2D1PathGeometry> g;
        factory_->CreatePathGeometry(&g);
        ComPtr<ID2D1GeometrySink> s;
        g->Open(&s);
        PathParser pp{iconPath(id), s.Get()};
        pp.run();
        s->Close();
        icons_[i] = g;
    }
    return icons_[i].Get();
}

void Gfx::icon(Icon id, const Rect& r, Color c, float stroke) {
    ID2D1PathGeometry* g = iconGeometry(id);
    if (!g) return;
    float k = std::min(r.w, r.h) / 24.0f;
    D2D1_MATRIX_3X2_F cur;
    dc_->GetTransform(&cur);
    D2D1_MATRIX_3X2_F m = {k, 0, 0, k, r.x + (r.w - 24 * k) * 0.5f, r.y + (r.h - 24 * k) * 0.5f};
    dc_->SetTransform(mulM(m, cur));
    dc_->DrawGeometry(g, brush(c), stroke, roundStroke_.Get());
    dc_->SetTransform(cur);
}


// ---------------------------------------------------------------- extra primitives (Scrolls)

void Gfx::pie(float cx, float cy, float radius, float a0, float a1, Color c) {
    if (a1 - a0 <= 0.0005f) return;
    if (a1 - a0 >= 2 * kPi - 0.0005f) { circle(cx, cy, radius, c); return; }
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure({cx, cy}, D2D1_FIGURE_BEGIN_FILLED);
    s->AddLine({cx + radius * std::sin(a0), cy - radius * std::cos(a0)});
    s->AddArc({{cx + radius * std::sin(a1), cy - radius * std::cos(a1)}, {radius, radius}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
               (a1 - a0) > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    dc_->FillGeometry(g.Get(), brush(c));
}

void Gfx::polygon(const std::vector<Pt>& pts, Color fill) {
    if (pts.size() < 3) return;
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure({pts[0].x, pts[0].y}, D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 1; i < pts.size(); ++i) s->AddLine({pts[i].x, pts[i].y});
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    dc_->FillGeometry(g.Get(), brush(fill));
}

// Rounded blob around a convex hull: offset each edge outwards and join with arcs.
void Gfx::smoothBlob(const std::vector<Pt>& hull, float inflate, Color fill, Color stroke) {
    if (hull.empty()) return;
    if (hull.size() == 1) { circle(hull[0].x, hull[0].y, inflate, fill); if (stroke.a > 0) ring(hull[0].x, hull[0].y, inflate, stroke, 1); return; }
    ComPtr<ID2D1PathGeometry> g;
    factory_->CreatePathGeometry(&g);
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    size_t n = hull.size();
    if (n == 2) {
        // capsule around a segment; both caps sweep counter-clockwise on screen
        Pt a = hull[0], b = hull[1];
        float dx = b.x - a.x, dy = b.y - a.y, len = std::max(0.001f, std::sqrt(dx * dx + dy * dy));
        Pt nm{-dy / len * inflate, dx / len * inflate};
        s->BeginFigure({a.x + nm.x, a.y + nm.y}, D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine({b.x + nm.x, b.y + nm.y});
        s->AddArc({{b.x - nm.x, b.y - nm.y}, {inflate, inflate}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        s->AddLine({a.x - nm.x, a.y - nm.y});
        s->AddArc({{a.x + nm.x, a.y + nm.y}, {inflate, inflate}, 0, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        s->Close();
        dc_->FillGeometry(g.Get(), brush(fill));
        if (stroke.a > 0) dc_->DrawGeometry(g.Get(), brush(stroke), 1.0f, roundStroke_.Get());
        return;
    }
    auto normal = [&](size_t i) {
        Pt a = hull[i], b = hull[(i + 1) % n];
        float dx = b.x - a.x, dy = b.y - a.y, len = std::max(0.001f, std::sqrt(dx * dx + dy * dy));
        return Pt{dy / len, -dx / len};  // outward for counter-clockwise hull in y-down space
    };
    // orientation check: make normals point away from centroid
    float cx = 0, cy = 0;
    for (auto& p : hull) { cx += p.x; cy += p.y; }
    cx /= n; cy /= n;
    float sign = 1;
    { Pt nn = normal(0); Pt m{(hull[0].x + hull[1 % n].x) / 2, (hull[0].y + hull[1 % n].y) / 2}; if ((m.x - cx) * nn.x + (m.y - cy) * nn.y < 0) sign = -1; }
    for (size_t i = 0; i < n; ++i) {
        Pt nn = normal(i);
        nn.x *= sign; nn.y *= sign;
        Pt a{hull[i].x + nn.x * inflate, hull[i].y + nn.y * inflate}, b{hull[(i + 1) % n].x + nn.x * inflate, hull[(i + 1) % n].y + nn.y * inflate};
        if (i == 0) s->BeginFigure({a.x, a.y}, D2D1_FIGURE_BEGIN_FILLED);
        else s->AddArc({{a.x, a.y}, {inflate, inflate}, 0, sign > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        s->AddLine({b.x, b.y});
    }
    Pt n0 = normal(0);
    n0.x *= sign; n0.y *= sign;
    s->AddArc({{hull[0].x + n0.x * inflate, hull[0].y + n0.y * inflate}, {inflate, inflate}, 0,
               sign > 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    dc_->FillGeometry(g.Get(), brush(fill));
    if (stroke.a > 0) dc_->DrawGeometry(g.Get(), brush(stroke), 1.0f, roundStroke_.Get());
}

void Gfx::dashedRound(const Rect& r, float radius, Color c, float width) {
    Rect q = r.inset(width * 0.5f);
    dc_->DrawRoundedRectangle({drect(q), radius, radius}, brush(c), width, dashStroke_.Get());
}

void Gfx::dashedLine(float x1, float y1, float x2, float y2, Color c, float width) {
    dc_->DrawLine({x1, y1}, {x2, y2}, brush(c), width, dashStroke_.Get());
}

IDWriteTextLayout* Gfx::wrapLayout(std::wstring_view s, Font f, float width) {
    std::wstring key;
    key.reserve(s.size() + 16);
    key += L'W';
    key += wchar_t('A' + (int)f);
    key += std::to_wstring((int)(width * 4));
    key += L'|';
    key += s;
    auto it = richLayouts_.find(key);
    if (it != richLayouts_.end()) return it->second.Get();
    ComPtr<IDWriteTextLayout> l;
    IDWriteTextFormat* fmt = wrapFormats_[(int)f].Get();
    if (!fmt) return nullptr;
    std::wstring src(s);
    if (src.empty()) src = L" ";
    if (FAILED(dwrite_->CreateTextLayout(src.data(), (UINT32)src.size(), fmt, std::max(1.0f, width), 100000.0f, &l))) return nullptr;
    IDWriteTextLayout* raw = l.Get();
    richLayouts_.emplace(std::move(key), std::move(l));
    return raw;
}

float Gfx::richText(std::wstring_view s, const std::vector<Span>& spans, const Rect& r, Font f, Color c, bool measureOnly, bool strikeAll) {
    if (r.w <= 0) return 0;
    std::wstring key;
    key.reserve(s.size() + 24 + spans.size() * 6);
    key += L'R';
    key += wchar_t('A' + (int)f);
    key += strikeAll ? L'S' : L's';
    key += std::to_wstring((int)(r.w * 4));
    for (auto& sp : spans) { key += L','; key += std::to_wstring(sp.start); key += L':'; key += std::to_wstring(sp.len); key += L':'; key += std::to_wstring(sp.style); }
    key += L'|';
    key += s;
    IDWriteTextLayout* l = nullptr;
    auto it = richLayouts_.find(key);
    if (it != richLayouts_.end()) l = it->second.Get();
    else {
        ComPtr<IDWriteTextLayout> nl;
        IDWriteTextFormat* fmt = wrapFormats_[(int)f].Get();
        if (!fmt) return 0;
        std::wstring src(s);
        if (src.empty()) src = L" ";
        if (FAILED(dwrite_->CreateTextLayout(src.data(), (UINT32)src.size(), fmt, std::max(1.0f, r.w), 100000.0f, &nl))) return 0;
        for (auto& sp : spans) {
            DWRITE_TEXT_RANGE tr{(UINT32)sp.start, (UINT32)sp.len};
            if (sp.style & 1) nl->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, tr);
            if (sp.style & 2) nl->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, tr);
            if (sp.style & 4) nl->SetStrikethrough(TRUE, tr);
            if (sp.style & 8) nl->SetFontFamilyName(monoFamily_.c_str(), tr);
        }
        if (strikeAll) nl->SetStrikethrough(TRUE, {0, (UINT32)src.size()});
        l = nl.Get();
        richLayouts_.emplace(std::move(key), std::move(nl));
    }
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    if (!measureOnly && !s.empty()) dc_->DrawTextLayout({r.x, std::round(r.y * scale()) / scale()}, l, brush(c), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    return m.height;
}

int Gfx::hitTestWrapped(std::wstring_view s, Font f, float width, float x, float y) {
    if (s.empty()) return 0;
    IDWriteTextLayout* l = wrapLayout(s, f, width);
    if (!l) return 0;
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS hm{};
    l->HitTestPoint(x, y, &trailing, &inside, &hm);
    int idx = (int)hm.textPosition + (trailing ? (int)hm.length : 0);
    return std::clamp(idx, 0, (int)s.size());
}

void Gfx::caretWrapped(std::wstring_view s, Font f, float width, int index, float& x, float& y, float& h) {
    x = 0; y = 0; h = kFonts[(int)f].size * 1.42f;
    IDWriteTextLayout* l = wrapLayout(s, f, width);
    if (!l) return;
    DWRITE_HIT_TEST_METRICS hm{};
    bool trailing = false;
    UINT32 pos = (UINT32)std::clamp(index, 0, (int)s.size());
    // at a line break, put the caret on the next line
    if (pos > 0 && pos == s.size() && s[pos - 1] != L'\n') { pos -= 1; trailing = true; }
    l->HitTestTextPosition(pos, trailing, &x, &y, &hm);
    h = hm.height > 0 ? hm.height : h;
}

std::vector<Rect> Gfx::rangeRectsWrapped(std::wstring_view s, Font f, float width, int a, int b) {
    std::vector<Rect> out;
    if (a >= b || s.empty()) return out;
    IDWriteTextLayout* l = wrapLayout(s, f, width);
    if (!l) return out;
    UINT32 count = 0;
    l->HitTestTextRange((UINT32)a, (UINT32)(b - a), 0, 0, nullptr, 0, &count);
    if (!count) return out;
    std::vector<DWRITE_HIT_TEST_METRICS> hm(count);
    l->HitTestTextRange((UINT32)a, (UINT32)(b - a), 0, 0, hm.data(), count, &count);
    for (UINT32 i = 0; i < count; ++i) out.push_back({hm[i].left, hm[i].top, std::max(hm[i].width, 4.0f), hm[i].height});
    return out;
}

int Gfx::lineStartWrapped(std::wstring_view s, Font f, float width, int index, int deltaLines, float keepX) {
    float x, y, h;
    caretWrapped(s, f, width, index, x, y, h);
    float ty = y + h * 0.5f + deltaLines * h;
    if (ty < 0) return 0;
    IDWriteTextLayout* l = wrapLayout(s, f, width);
    if (!l) return index;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    if (ty > m.height) return (int)s.size();
    return hitTestWrapped(s, f, width, keepX, ty);
}

// ---------------------------------------------------------------- state

void Gfx::pushClip(const Rect& r) { dc_->PushAxisAlignedClip(drect(r), D2D1_ANTIALIAS_MODE_ALIASED); }
void Gfx::popClip() { dc_->PopAxisAlignedClip(); }

void Gfx::pushOpacity(float a) {
    D2D1_LAYER_PARAMETERS1 lp{};
    lp.contentBounds = {-1e6f, -1e6f, 1e6f, 1e6f};
    lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
    lp.maskTransform = identity();
    lp.opacity = std::clamp(a, 0.0f, 1.0f);
    lp.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
    if (!dc_ || !drawing_) return;   // no device (lost mid-frame): nothing to draw on, nothing to pop later
    dc_->PushLayer(&lp, nullptr);
    ++layerDepth_;
}

void Gfx::popOpacity() {
    if (layerDepth_ <= 0) return;
    --layerDepth_;
    if (dc_ && drawing_) dc_->PopLayer();
}

void Gfx::pushTranslate(float dx, float dy) {
    D2D1_MATRIX_3X2_F cur;
    dc_->GetTransform(&cur);
    transforms_.push_back(cur);
    D2D1_MATRIX_3X2_F t = {1, 0, 0, 1, dx, dy};
    dc_->SetTransform(mulM(t, cur));
}

void Gfx::popTranslate() {
    if (transforms_.empty()) return;
    dc_->SetTransform(transforms_.back());
    transforms_.pop_back();
}

}  // namespace sc::ui
