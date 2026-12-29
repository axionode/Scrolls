// Spreadsheet model, values and number formats, XLSX and CSV (ADR-0026). Portable: miniz + pugixml.
#include "formats/sheet.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#include "core/text.h"
#include "core/u16.h"
#include "formats/formats.h"
#include "pugixml.hpp"

namespace sc::sheet {

// ---------------------------------------------------------------- model

int Sheet::usedCols() const {
    int m = 0;
    for (auto& [k, c] : cells) m = std::max(m, keyCol(k) + 1);
    return m;
}

int Workbook::sheetIndex(const std::string& name) const {
    std::wstring n = lower(fromUtf8(name));
    for (size_t i = 0; i < sheets.size(); ++i)
        if (lower(fromUtf8(sheets[i].name)) == n) return (int)i;
    return -1;
}

uint16_t Workbook::styleId(const Style& s) {
    for (size_t i = 0; i < styles.size(); ++i)
        if (styles[i] == s) return (uint16_t)i;
    if (styles.size() >= 60000) return 0;
    styles.push_back(s);
    return (uint16_t)(styles.size() - 1);
}

std::string colName(int c) {
    std::string s;
    ++c;
    while (c > 0) {
        int r = (c - 1) % 26;
        s.insert(s.begin(), (char)('A' + r));
        c = (c - 1) / 26;
    }
    return s;
}

std::string cellName(int r, int c) { return colName(c) + std::to_string(r + 1); }

bool parseCellName(const std::string& s, int& r, int& c) {
    size_t i = 0;
    if (i < s.size() && s[i] == '$') ++i;
    int col = 0, n = 0;
    while (i < s.size() && isalpha((unsigned char)s[i]) && n < 3) { col = col * 26 + (toupper((unsigned char)s[i]) - 'A' + 1); ++i; ++n; }
    if (!n) return false;
    if (i < s.size() && s[i] == '$') ++i;
    long long row = 0;
    int d = 0;
    while (i < s.size() && isdigit((unsigned char)s[i]) && d < 8) { row = row * 10 + (s[i] - '0'); ++i; ++d; }
    if (!d || i != s.size() || row < 1 || row > kMaxRows || col > kMaxCols) return false;
    r = (int)row - 1;
    c = col - 1;
    return true;
}

// ---------------------------------------------------------------- dates

static long daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static void civilFromDays(long z, int& y, int& m, int& d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    d = (int)(doy - (153 * mp + 2) / 5 + 1);
    m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y = (int)(yy + (m <= 2));
}

double dateSerial(int y, int m, int d) {
    // months and days may overflow, as in Excel's DATE
    y += (m - 1) / 12;
    m = (m - 1) % 12 + 1;
    if (m <= 0) { m += 12; y -= 1; }
    long days = daysFromCivil(y, m, 1) + (d - 1) - daysFromCivil(1899, 12, 30);
    // Excel counts 29 February 1900 that never was
    if (days < 61 && days > 0) days -= 1;
    return (double)days;
}

void serialToDate(double serial, int& y, int& m, int& d, int& hh, int& mm, int& ss) {
    long days = (long)std::floor(serial);
    double frac = serial - (double)days;
    long secs = (long)std::llround(frac * 86400.0);
    if (secs >= 86400) { secs -= 86400; days += 1; }
    if (days == 60) { y = 1900; m = 2; d = 29; }
    else {
        long dd = days < 60 && days > 0 ? days + 1 : days;
        civilFromDays(dd + daysFromCivil(1899, 12, 30), y, m, d);
    }
    hh = (int)(secs / 3600);
    mm = (int)(secs / 60 % 60);
    ss = (int)(secs % 60);
}

// ---------------------------------------------------------------- numbers and formats

std::string numberText(double v, char decimal) {
    if (!std::isfinite(v)) return "#NUM!";
    if (v == 0) return "0";
    char buf[64];
    double a = std::fabs(v);
    if (a >= 1e11 || a < 1e-9) {
        snprintf(buf, sizeof buf, "%.5E", v);
        // 1.23450E+12 -> 1.2345E+12
        std::string s = buf;
        size_t e = s.find('E');
        std::string m = s.substr(0, e), x = s.substr(e);
        while (!m.empty() && m.back() == '0') m.pop_back();
        if (!m.empty() && m.back() == '.') m.pop_back();
        s = m + x;
        if (decimal != '.') std::replace(s.begin(), s.end(), '.', decimal);
        return s;
    }
    // General shows up to 11 significant characters
    int digits = 15;
    snprintf(buf, sizeof buf, "%.*g", digits, v);
    std::string s = buf;
    if (s.find('e') != std::string::npos) { snprintf(buf, sizeof buf, "%.10f", v); s = buf; }
    int intDigits = (int)std::floor(std::log10(a)) + 1;
    int allowed = std::max(0, 10 - std::max(intDigits, 1));
    snprintf(buf, sizeof buf, "%.*f", allowed, v);
    s = buf;
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    if (decimal != '.') std::replace(s.begin(), s.end(), '.', decimal);
    return s;
}

static std::string builtinCode(int id) {
    switch (id) {
        case 1: return "0";
        case 2: return "0.00";
        case 3: return "#,##0";
        case 4: return "#,##0.00";
        case 9: return "0%";
        case 10: return "0.00%";
        case 11: return "0.00E+00";
        case 12: return "# ?/?";
        case 14: return "dd.mm.yyyy";
        case 15: return "d-mmm-yy";
        case 16: return "d-mmm";
        case 17: return "mmm-yy";
        case 18: return "h:mm AM/PM";
        case 19: return "h:mm:ss AM/PM";
        case 20: return "h:mm";
        case 21: return "h:mm:ss";
        case 22: return "dd.mm.yyyy h:mm";
        case 37: return "#,##0 ;(#,##0)";
        case 38: return "#,##0 ;[Red](#,##0)";
        case 39: return "#,##0.00;(#,##0.00)";
        case 40: return "#,##0.00;[Red](#,##0.00)";
        case 45: return "mm:ss";
        case 46: return "[h]:mm:ss";
        case 47: return "mmss.0";
        case 48: return "##0.0E+0";
        case 49: return "@";
        default: return "";
    }
}

static std::string formatCode(const Workbook& wb, const Style& st) {
    if (!st.fmtCode.empty()) return st.fmtCode;
    (void)wb;
    return builtinCode(st.numFmt);
}

static bool isDateCode(const std::string& code) {
    bool inQ = false;
    for (size_t i = 0; i < code.size(); ++i) {
        char c = code[i];
        if (c == '"') { inQ = !inQ; continue; }
        if (inQ) continue;
        if (c == '\\' || c == '_' || c == '*') { ++i; continue; }
        if (c == '[') {
            size_t e = code.find(']', i);
            std::string in = code.substr(i + 1, e == std::string::npos ? 0 : e - i - 1);
            if (!in.empty() && (in[0] == 'h' || in[0] == 'm' || in[0] == 's' || in[0] == 'H' || in[0] == 'M' || in[0] == 'S')) return true;
            if (e == std::string::npos) break;
            i = e;
            continue;
        }
        char l = (char)tolower((unsigned char)c);
        if (l == 'y' || l == 'd' || l == 'h' || l == 's') return true;
        if (l == 'm') return true;
    }
    return false;
}

static const char* kMonthsEn[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static const char* kDaysEn[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

static std::string formatDate(double v, const std::string& code) {
    int y, m, d, hh, mi, ss;
    serialToDate(v, y, m, d, hh, mi, ss);
    bool ampm = code.find("AM/PM") != std::string::npos || code.find("am/pm") != std::string::npos;
    std::string out;
    bool inQ = false;
    // 'm' after h or before s means minutes
    std::string lc;
    for (char c : code) lc += (char)tolower((unsigned char)c);
    for (size_t i = 0; i < code.size();) {
        char c = code[i];
        if (c == '"') { inQ = !inQ; ++i; continue; }
        if (inQ) { out += c; ++i; continue; }
        if (c == '\\' && i + 1 < code.size()) { out += code[i + 1]; i += 2; continue; }
        if (c == '[') {
            size_t e = code.find(']', i);
            if (e == std::string::npos) break;
            std::string in = lc.substr(i + 1, e - i - 1);
            if (in == "h" || in == "hh") out += std::to_string((long)std::floor(v * 24));
            else if (in == "mm" || in == "m") out += std::to_string((long)std::floor(v * 1440));
            else if (in == "ss" || in == "s") out += std::to_string((long)std::floor(v * 86400));
            i = e + 1;
            continue;
        }
        if (lc.compare(i, 5, "am/pm") == 0) { out += hh < 12 ? "AM" : "PM"; i += 5; continue; }
        char l = lc[i];
        size_t n = 1;
        while (i + n < lc.size() && lc[i + n] == l) ++n;
        char b[32];
        if (l == 'y') { if (n <= 2) snprintf(b, sizeof b, "%02d", y % 100); else snprintf(b, sizeof b, "%04d", y); out += b; }
        else if (l == 'd') {
            if (n == 1) out += std::to_string(d);
            else if (n == 2) { snprintf(b, sizeof b, "%02d", d); out += b; }
            else {
                long dw = (daysFromCivil(y, m, d) % 7 + 11) % 7;   // 1970-01-01 was a Thursday
                std::string nm = kDaysEn[dw];
                out += n == 3 ? nm.substr(0, 3) : nm;
            }
        } else if (l == 'h') {
            int h = ampm ? (hh % 12 == 0 ? 12 : hh % 12) : hh;
            if (n == 1) out += std::to_string(h);
            else { snprintf(b, sizeof b, "%02d", h); out += b; }
        } else if (l == 's') {
            if (n == 1) out += std::to_string(ss);
            else { snprintf(b, sizeof b, "%02d", ss); out += b; }
        } else if (l == 'm') {
            // minutes when it follows an hour or precedes seconds
            bool minutes = false;
            for (size_t k = i; k-- > 0;) { char p = lc[k]; if (p == 'h') { minutes = true; break; } if (p == 'd' || p == 'y' || p == 'm') break; }
            for (size_t k = i + n; k < lc.size() && !minutes; ++k) { char p = lc[k]; if (p == 's') { minutes = true; break; } if (p == 'd' || p == 'y' || p == 'h' || p == 'm') break; }
            if (minutes && n <= 2) { if (n == 1) out += std::to_string(mi); else { snprintf(b, sizeof b, "%02d", mi); out += b; } }
            else if (n == 1) out += std::to_string(m);
            else if (n == 2) { snprintf(b, sizeof b, "%02d", m); out += b; }
            else { std::string nm = kMonthsEn[(m + 11) % 12]; out += n == 3 ? nm.substr(0, 3) : n == 5 ? nm.substr(0, 1) : nm; }
        } else if (l == '0' && !out.empty() && out.back() == '.') {
            double f = v * 86400 - std::floor(v * 86400);
            snprintf(b, sizeof b, "%0*d", (int)n, (int)(f * std::pow(10, n)));
            out += b;
        } else {
            out.append(code, i, n);
        }
        i += n;
    }
    return out;
}

static std::string groupThousands(const std::string& digits, char sep) {
    std::string o;
    int n = (int)digits.size();
    for (int i = 0; i < n; ++i) {
        o += digits[(size_t)i];
        int left = n - 1 - i;
        if (left > 0 && left % 3 == 0) o += sep;
    }
    return o;
}

static std::string formatNumber(double v, std::string code, char decimal) {
    // sections: positive;negative;zero;text
    std::vector<std::string> sec;
    {
        bool inQ = false;
        std::string cur;
        for (size_t i = 0; i < code.size(); ++i) {
            char c = code[i];
            if (c == '"') inQ = !inQ;
            if (c == ';' && !inQ) { sec.push_back(cur); cur.clear(); continue; }
            cur += c;
        }
        sec.push_back(cur);
    }
    std::string fmt = sec[0];
    bool negSection = false;
    if (v < 0 && sec.size() > 1 && !sec[1].empty()) { fmt = sec[1]; negSection = true; v = -v; }
    else if (v == 0 && sec.size() > 2 && !sec[2].empty()) fmt = sec[2];
    std::string prefix, suffix;
    int decimals = 0;
    bool thousands = false, percent = false, sci = false, seenDigit = false, inDec = false;
    bool inQ = false;
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        std::string& lit = seenDigit ? suffix : prefix;
        if (c == '"') { inQ = !inQ; continue; }
        if (inQ) { lit += c; continue; }
        if (c == '\\' && i + 1 < fmt.size()) { lit += fmt[++i]; continue; }
        if (c == '_' && i + 1 < fmt.size()) { lit += ' '; ++i; continue; }
        if (c == '*' && i + 1 < fmt.size()) { ++i; continue; }
        if (c == '[') {
            size_t e = fmt.find(']', i);
            if (e == std::string::npos) break;
            std::string in = fmt.substr(i + 1, e - i - 1);
            if (in.size() > 1 && in[0] == '$') {
                size_t dash = in.find('-');
                lit += in.substr(1, dash == std::string::npos ? std::string::npos : dash - 1);
            }
            i = e;
            continue;
        }
        if (c == '0' || c == '#' || c == '?') { seenDigit = true; if (inDec) ++decimals; continue; }
        if (c == '.') { if (seenDigit || i + 1 < fmt.size()) { inDec = true; seenDigit = true; } continue; }
        if (c == ',' && seenDigit && !inDec) { thousands = true; continue; }
        if (c == '%') { percent = true; lit += '%'; continue; }
        if ((c == 'E' || c == 'e') && seenDigit) { sci = true; break; }
        if (c == '@') { continue; }
        lit += c;
    }
    if (!seenDigit && !percent) return prefix;   // a text-only section
    if (percent) v *= 100;
    char buf[400];
    std::string body;
    if (sci) {
        snprintf(buf, sizeof buf, "%.*E", decimals, v);
        body = buf;
    } else {
        if (std::fabs(v) >= 1e300) return "#";
        snprintf(buf, sizeof buf, "%.*f", decimals, v);
        body = buf;
        bool neg = !body.empty() && body[0] == '-';
        if (neg) body = body.substr(1);
        size_t dot = body.find('.');
        std::string ip = body.substr(0, dot), fp = dot == std::string::npos ? "" : body.substr(dot + 1);
        if (thousands) ip = groupThousands(ip, decimal == ',' ? ' ' : ',');
        body = ip + (fp.empty() ? "" : std::string(1, decimal) + fp);
        bool allZero = body.find_first_not_of("0., ") == std::string::npos;
        if (neg && !allZero) body = "-" + body;
    }
    if (sci && decimal != '.') std::replace(body.begin(), body.end(), '.', decimal);
    (void)negSection;
    return prefix + body + suffix;
}

std::string formatWith(double v, const std::string& code, char decimal) { return formatNumber(v, code, decimal); }

std::string display(const Workbook& wb, const Cell& c, char decimal) {
    switch (c.type) {
        case VType::Empty: return "";
        case VType::Str: return c.str;
        case VType::Err: return c.str;
        case VType::Bool: return c.num != 0 ? "TRUE" : "FALSE";
        case VType::Num: break;
    }
    const Style& st = c.style < wb.styles.size() ? wb.styles[c.style] : wb.styles[0];
    std::string code = formatCode(wb, st);
    if (code.empty() || code == "General" || code == "@") return numberText(c.num, decimal);
    if (isDateCode(code)) {
        if (c.num < 0 || c.num > 2958465) return numberText(c.num, decimal);
        std::string s = code;
        size_t semi = s.find(';');
        if (semi != std::string::npos) s = s.substr(0, semi);
        return formatDate(c.num, s);
    }
    return formatNumber(c.num, code, decimal);
}

std::string editText(const Workbook& wb, const Cell& c, char decimal) {
    if (!c.formula.empty()) return "=" + c.formula;
    if (c.type == VType::Num) {
        const Style& st = c.style < wb.styles.size() ? wb.styles[c.style] : wb.styles[0];
        std::string code = formatCode(wb, st);
        if (!code.empty() && isDateCode(code) && c.num >= 0 && c.num < 2958466) {
            bool time = c.num != std::floor(c.num);
            return formatDate(c.num, time ? "dd.mm.yyyy hh:mm:ss" : "dd.mm.yyyy");
        }
        if (code.find('%') != std::string::npos) return numberText(c.num * 100, decimal) + "%";
        // the full value, not the rounded display
        char buf[64];
        snprintf(buf, sizeof buf, "%.15g", c.num);
        std::string s = buf;
        if (s.find('e') != std::string::npos) return numberText(c.num, decimal);
        if (decimal != '.') std::replace(s.begin(), s.end(), '.', decimal);
        return s;
    }
    if (c.type == VType::Bool) return c.num != 0 ? "TRUE" : "FALSE";
    if (c.type == VType::Str && !c.str.empty() && (c.str[0] == '=' || c.str[0] == '\'')) return "'" + c.str;
    return c.str;
}

int parseInput(const std::string& in, Cell& out, bool decimalComma) {
    Cell c;
    c.style = out.style;
    out = c;
    std::string s = in;
    if (s.empty()) return -1;
    if (s[0] == '\'') { out.type = VType::Str; out.str = s.substr(1); return -1; }
    if (s[0] == '=' && s.size() > 1) {
        out.formula = normalizeFormula(s.substr(1));
        out.type = VType::Num;
        return -1;
    }
    std::string t;
    for (char ch : s) if (ch != ' ' && ch != '\xA0') t += ch;
    // non-breaking spaces as thousand separators: "1 234,5"
    {
        std::string u;
        for (size_t i = 0; i < t.size(); ++i) {
            if ((unsigned char)t[i] == 0xC2 && i + 1 < t.size() && (unsigned char)t[i + 1] == 0xA0) { ++i; continue; }
            if ((unsigned char)t[i] == 0xE2 && i + 2 < t.size() && (unsigned char)t[i + 1] == 0x80 && (unsigned char)t[i + 2] == 0xAF) { i += 2; continue; }
            u += t[i];
        }
        t = u;
    }
    std::wstring up = upper(fromUtf8(t));
    if (up == L"TRUE" || up == L"ИСТИНА") { out.type = VType::Bool; out.num = 1; return -1; }
    if (up == L"FALSE" || up == L"ЛОЖЬ") { out.type = VType::Bool; out.num = 0; return -1; }
    // dates: 13.12.2026, 13/12/2026, 2026-12-13
    {
        int a = 0, b = 0, y = 0;
        char s1 = 0, s2 = 0;
        int used = 0;
        if (sscanf(t.c_str(), "%4d-%2d-%2d%n", &y, &a, &b, &used) == 3 && used == (int)t.size() && y > 1899 && a >= 1 && a <= 12 && b >= 1 && b <= 31) {
            out.type = VType::Num;
            out.num = dateSerial(y, a, b);
            return 14;
        }
        used = 0;
        if (sscanf(t.c_str(), "%2d%c%2d%c%4d%n", &a, &s1, &b, &s2, &y, &used) == 5 && used == (int)t.size() && s1 == s2 && (s1 == '.' || s1 == '/') &&
            a >= 1 && a <= 31 && b >= 1 && b <= 12 && (y > 1899 || y < 100)) {
            if (y < 100) y += y < 50 ? 2000 : 1900;
            out.type = VType::Num;
            out.num = dateSerial(y, b, a);
            return 14;
        }
    }
    // numbers: leading zeros stay text (phone numbers, codes)
    std::string n = t;
    bool pct = !n.empty() && n.back() == '%';
    if (pct) n.pop_back();
    bool neg = false;
    if (n.size() > 2 && n.front() == '(' && n.back() == ')') { neg = true; n = n.substr(1, n.size() - 2); }
    size_t commas = std::count(n.begin(), n.end(), ','), dots = std::count(n.begin(), n.end(), '.');
    if (commas == 1 && dots == 0) {
        size_t p = n.find(',');
        size_t after = n.size() - p - 1;
        // 1,5 is a decimal comma; 1,500 is ambiguous: a decimal for Russian-style input, thousands otherwise
        if (decimalComma || after != 3) n[p] = '.';
        else n.erase(p, 1);
    } else if (commas >= 1 && dots <= 1) {
        // 1,234,567.89
        std::string m;
        for (char ch : n) if (ch != ',') m += ch;
        n = m;
    }
    if (!n.empty()) {
        bool ok = true, digit = false;
        for (size_t i = 0; i < n.size(); ++i) {
            char ch = n[i];
            if (isdigit((unsigned char)ch)) { digit = true; continue; }
            if (ch == '.' || ((ch == '-' || ch == '+') && i == 0)) continue;
            if ((ch == 'e' || ch == 'E') && digit && i + 1 < n.size()) {
                if (n[i + 1] == '-' || n[i + 1] == '+') ++i;
                continue;
            }
            ok = false;
            break;
        }
        size_t firstDigit = n.find_first_of("0123456789");
        bool leadingZero = firstDigit != std::string::npos && n[firstDigit] == '0' && firstDigit + 1 < n.size() && isdigit((unsigned char)n[firstDigit + 1]);
        if (ok && digit && !leadingZero) {
            char* end = nullptr;
            double v = std::strtod(n.c_str(), &end);
            if (end && *end == 0 && std::isfinite(v) && n.size() <= 20) {
                if (neg) v = -v;
                if (pct) v /= 100;
                out.type = VType::Num;
                out.num = v;
                return pct ? 10 : -1;
            }
        }
    }
    out.type = VType::Str;
    out.str = s;
    return -1;
}

// ---------------------------------------------------------------- structure

static void eachFormula(Workbook& wb, const std::function<void(const std::string& own, std::string& f)>& fn) {
    for (auto& sh : wb.sheets)
        for (auto& [k, c] : sh.cells)
            if (!c.formula.empty()) fn(sh.name, c.formula);
}

static void moveLines(Sheet& sh, bool rows, int at, int n) {
    // cells
    std::map<uint64_t, Cell> moved;
    for (auto& [k, c] : sh.cells) {
        int r = keyRow(k), col = keyCol(k);
        int& x = rows ? r : col;
        if (n > 0) { if (x >= at) x += n; }
        else {
            if (x >= at && x < at - n) continue;
            if (x >= at - n) x += n;
        }
        if (r >= kMaxRows || col >= kMaxCols) continue;
        moved.emplace(key(r, col), std::move(c));
    }
    sh.cells = std::move(moved);
    // sizes
    std::map<int, float>& sizes = rows ? sh.rowH : sh.colW;
    std::map<int, float> ns;
    for (auto& [i, v] : sizes) {
        int x = i;
        if (n > 0) { if (x >= at) x += n; }
        else {
            if (x >= at && x < at - n) continue;
            if (x >= at - n) x += n;
        }
        ns[x] = v;
    }
    sizes = std::move(ns);
    if (rows) {
        std::set<int> na;
        for (int i : sh.autoRows) {
            int x = i;
            if (n > 0) { if (x >= at) x += n; }
            else {
                if (x >= at && x < at - n) continue;
                if (x >= at - n) x += n;
            }
            na.insert(x);
        }
        sh.autoRows = std::move(na);
    }
    // merges
    std::vector<Range> nm;
    for (Range m : sh.merges) {
        int& lo = rows ? m.r0 : m.c0;
        int& hi = rows ? m.r1 : m.c1;
        if (n > 0) {
            if (lo >= at) lo += n;
            if (hi >= at) hi += n;
        } else {
            int end = at - n;
            if (lo >= at && hi < end) continue;
            auto edge = [&](int v, bool isLo) { return v < at ? v : v >= end ? v + n : (isLo ? at : at - 1); };
            lo = edge(lo, true);
            hi = edge(hi, false);
            if (hi < lo) continue;
        }
        if (m.r0 == m.r1 && m.c0 == m.c1) continue;
        nm.push_back(m);
    }
    sh.merges = std::move(nm);
    // frozen panes stay where they are unless the lines inside them go
    int& fz = rows ? sh.freezeRows : sh.freezeCols;
    if (n < 0 && at < fz) fz = std::max(at, fz + n);
    else if (n > 0 && at < fz) fz += n;
}

static void structural(Workbook& wb, int sheet, bool rows, int at, int n) {
    if (sheet < 0 || sheet >= (int)wb.sheets.size() || n == 0) return;
    std::string target = wb.sheets[(size_t)sheet].name;
    eachFormula(wb, [&](const std::string& own, std::string& f) { f = adjustFormula(f, own, target, rows, at, n); });
    moveLines(wb.sheets[(size_t)sheet], rows, at, n);
    wb.recalc();
}

void insertRows(Workbook& wb, int s, int at, int n) { structural(wb, s, true, at, n); }
void deleteRows(Workbook& wb, int s, int at, int n) { structural(wb, s, true, at, -n); }
void insertCols(Workbook& wb, int s, int at, int n) { structural(wb, s, false, at, n); }
void deleteCols(Workbook& wb, int s, int at, int n) { structural(wb, s, false, at, -n); }

void renameSheet(Workbook& wb, int s, const std::string& name) {
    if (s < 0 || s >= (int)wb.sheets.size() || name.empty()) return;
    std::string from = wb.sheets[(size_t)s].name;
    eachFormula(wb, [&](const std::string&, std::string& f) { f = renameInFormula(f, from, name); });
    wb.sheets[(size_t)s].name = name;
}

// ---------------------------------------------------------------- XLSX reading

namespace {

const char* lname(const char* n) {
    const char* c = strchr(n, ':');
    return c ? c + 1 : n;
}
bool is(const pugi::xml_node& n, const char* l) { return n.type() == pugi::node_element && strcmp(lname(n.name()), l) == 0; }
pugi::xml_node child(const pugi::xml_node& n, const char* l) {
    for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling())
        if (is(c, l)) return c;
    return {};
}
template <class F> void kids(const pugi::xml_node& n, const char* l, F fn) {
    for (pugi::xml_node c = n.first_child(); c; c = c.next_sibling())
        if (is(c, l)) fn(c);
}
const char* attr(const pugi::xml_node& n, const char* l) {
    for (pugi::xml_attribute a = n.first_attribute(); a; a = a.next_attribute())
        if (strcmp(lname(a.name()), l) == 0) return a.value();
    return "";
}

bool loadXml(const Bytes& zip, const std::string& name, pugi::xml_document& x) {
    std::string s;
    if (!fmt::zipRead(zip, name, s)) return false;
    return (bool)x.load_buffer(s.data(), s.size(), pugi::parse_default | pugi::parse_ws_pcdata);
}

// _x000D_ escapes in OOXML strings
std::string unescapeX(const std::string& s) {
    if (s.find("_x") == std::string::npos) return s;
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '_' && i + 6 < s.size() && s[i + 1] == 'x' && s[i + 6] == '_') {
            unsigned v = 0;
            bool hex = true;
            for (int k = 2; k < 6; ++k) {
                char c = s[i + (size_t)k];
                if (!isxdigit((unsigned char)c)) { hex = false; break; }
                v = v * 16 + (unsigned)(isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10));
            }
            if (hex) {
                Text t;
                appendCodePoint(t, v);
                o += utf8Of(t);
                i += 6;
                continue;
            }
        }
        o += s[i];
    }
    return o;
}

std::string richText(const pugi::xml_node& si) {
    std::string out;
    for (pugi::xml_node c = si.first_child(); c; c = c.next_sibling()) {
        if (is(c, "t")) out += c.text().get();
        else if (is(c, "r")) { pugi::xml_node t = child(c, "t"); if (t) out += t.text().get(); }
    }
    return unescapeX(out);
}

// The colours of the workbook theme (xl/theme/theme1.xml) in the order cells name them: lt1, dk1, lt2, dk2,
// accent1..6, hlink, folHlink. The Office theme until a file brings its own.
thread_local std::vector<uint32_t> g_theme;
const uint32_t kOfficeTheme[12] = {0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72};

// tint as Excel applies it: towards black for negative values, towards white for positive ones
uint32_t tinted(uint32_t c, double tint) {
    if (tint == 0) return c;
    auto ch = [&](int v) {
        double o = tint < 0 ? v * (1.0 + tint) : v + (255 - v) * tint;
        return (uint32_t)std::clamp((int)std::lround(o), 0, 255);
    };
    return (ch((c >> 16) & 255) << 16) | (ch((c >> 8) & 255) << 8) | ch(c & 255);
}

}  // namespace

static const char* const kBorderNames[kBorderKinds] = {"", "thin", "medium", "thick", "double", "hair", "dashed", "dotted", "mediumDashed",
                                                        "dashDot", "mediumDashDot", "dashDotDot", "mediumDashDotDot", "slantDashDot"};
const char* borderName(int kind) { return kind > 0 && kind < kBorderKinds ? kBorderNames[kind] : ""; }
int borderKind(const char* name) {
    if (!name || !*name) return 0;
    for (int k = 1; k < kBorderKinds; ++k) if (!strcmp(name, kBorderNames[k])) return k;
    return 0;
}
int borderPx(int kind) { return kind == 3 ? 3 : kind == 2 || kind == 8 || kind == 10 || kind == 12 || kind == 13 ? 2 : 1; }
int borderPattern(int kind) { return kind == 4 ? 1 : kind == 5 || kind == 7 ? 3 : kind >= 6 ? 2 : 0; }

namespace {

int64_t argb(const pugi::xml_node& n) {
    const char* rgb = attr(n, "rgb");
    if (!*rgb) {
        double tint = *attr(n, "tint") ? atof(attr(n, "tint")) : 0;
        const char* th = attr(n, "theme");
        if (*th) {
            int i = atoi(th);
            if (i < 0 || i >= 12) return -1;
            return tinted((size_t)i < g_theme.size() ? g_theme[(size_t)i] : kOfficeTheme[i], tint);
        }
        const char* ix = attr(n, "indexed");
        if (*ix) {
            // the standard indexed palette; 64 and 65 are the system text and background
            static const uint32_t pal[56] = {
                0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080,
                0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF,
                0x800080, 0x800000, 0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC,
                0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};
            int i = atoi(ix);
            if (i >= 8 && i < 64) return tinted(pal[i - 8], tint);
            if (i >= 0 && i < 8) return pal[i];
            if (i == 64) return 0x000000;
        }
        return -1;
    }
    size_t n2 = strlen(rgb);
    if (n2 == 8) rgb += 2;
    else if (n2 != 6) return -1;
    return (int64_t)strtoul(rgb, nullptr, 16);
}

struct Rels { std::map<std::string, std::string> target; };
Rels readRels(const Bytes& zip, const std::string& path) {
    Rels r;
    pugi::xml_document x;
    if (!loadXml(zip, path, x)) return r;
    kids(x.document_element(), "Relationship", [&](pugi::xml_node n) { r.target[attr(n, "Id")] = attr(n, "Target"); });
    return r;
}

std::string resolve(const std::string& base, std::string t) {
    if (!t.empty() && t[0] == '/') return t.substr(1);
    std::string dir = base.substr(0, base.rfind('/') + 1);
    while (t.rfind("../", 0) == 0) {
        t = t.substr(3);
        if (!dir.empty()) dir.pop_back();
        dir = dir.substr(0, dir.rfind('/') + 1);
    }
    return dir + t;
}

}  // namespace

LoadResult readXlsx(const Bytes& data, Workbook& wb) {
    LoadResult res;
    wb = Workbook{};
    if (data.size() >= 8 && data[0] == 0xD0 && data[1] == 0xCF) {
        // an OLE file: a password-protected XLSX (EncryptedPackage stream) or an old Excel 97-2003 book
        static const char16_t kEnc[] = u"EncryptedPackage";
        const u8* b = reinterpret_cast<const u8*>(kEnc);
        Bytes pat(b, b + 32);
        bool enc = std::search(data.begin(), data.end(), pat.begin(), pat.end()) != data.end();
        res.error = enc ? "encrypted" : "oldxls";
        return res;
    }
    std::vector<std::string> names = fmt::zipNames(data);
    if (names.empty()) { res.error = "corrupt"; return res; }
    for (auto& n : names) {
        if (n.find("xl/charts/") == 0 || n.find("xl/chartsheets/") == 0) wb.lost.push_back("charts");
        if (n.find("vbaProject") != std::string::npos) wb.lost.push_back("macros");
        if (n.find("xl/pivotTables/") == 0 || n.find("xl/pivotCache/") == 0) wb.lost.push_back("pivots");
        if (n.find("xl/media/") == 0) wb.lost.push_back("pictures");
        if (n.find("xl/comments") == 0 || n.find("xl/threadedComments/") == 0) wb.lost.push_back("comments");
    }
    pugi::xml_document wx;
    if (!loadXml(data, "xl/workbook.xml", wx)) { res.error = "corrupt"; return res; }
    pugi::xml_node wroot = wx.document_element();
    if (pugi::xml_node pr = child(wroot, "workbookPr")) {
        std::string v = attr(pr, "date1904");
        wb.date1904 = v == "1" || v == "true";
    }
    Rels rels = readRels(data, "xl/_rels/workbook.xml.rels");

    // shared strings
    std::vector<std::string> sst;
    {
        pugi::xml_document sx;
        if (loadXml(data, "xl/sharedStrings.xml", sx)) kids(sx.document_element(), "si", [&](pugi::xml_node si) { sst.push_back(richText(si)); });
    }

    // the theme colours fills, fonts and borders may name
    g_theme.clear();
    {
        pugi::xml_document th;
        if (loadXml(data, "xl/theme/theme1.xml", th)) {
            pugi::xml_node cs = child(child(th.document_element(), "themeElements"), "clrScheme");
            static const char* order[12] = {"lt1", "dk1", "lt2", "dk2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
            if (cs) {
                g_theme.assign(kOfficeTheme, kOfficeTheme + 12);
                for (int k = 0; k < 12; ++k) {
                    pugi::xml_node c = child(cs, order[k]);
                    const char* v = attr(child(c, "srgbClr"), "val");
                    if (!*v) v = attr(child(c, "sysClr"), "lastClr");
                    if (strlen(v) == 6) g_theme[(size_t)k] = (uint32_t)strtoul(v, nullptr, 16);
                }
            }
        }
    }
    // styles: every cellXfs entry becomes a Style
    std::vector<uint16_t> xfMap;
    std::vector<bool> xfIsDate;
    {
        pugi::xml_document st;
        if (loadXml(data, "xl/styles.xml", st)) {
            pugi::xml_node root = st.document_element();
            std::map<int, std::string> codes;
            if (pugi::xml_node nf = child(root, "numFmts")) kids(nf, "numFmt", [&](pugi::xml_node n) { codes[atoi(attr(n, "numFmtId"))] = attr(n, "formatCode"); });
            struct FontInfo { bool b = false, i = false, u = false, s = false; int64_t color = -1; float size = 0; std::string name; };
            std::vector<FontInfo> fonts;
            if (pugi::xml_node fs = child(root, "fonts")) kids(fs, "font", [&](pugi::xml_node f) {
                FontInfo fi;
                auto on = [&](const char* nm) {
                    pugi::xml_node n = child(f, nm);
                    if (!n) return false;
                    std::string v = attr(n, "val");
                    return v.empty() || v == "1" || v == "true" || (strcmp(nm, "u") == 0 && v != "none");
                };
                fi.b = on("b");
                fi.i = on("i");
                fi.u = on("u");
                fi.s = on("strike");
                if (pugi::xml_node c = child(f, "color")) fi.color = argb(c);
                if (pugi::xml_node z = child(f, "sz")) fi.size = (float)atof(attr(z, "val"));
                if (pugi::xml_node nm = child(f, "name")) fi.name = attr(nm, "val");
                fonts.push_back(fi);
            });
            std::vector<int64_t> fills;
            if (pugi::xml_node fs = child(root, "fills")) kids(fs, "fill", [&](pugi::xml_node f) {
                int64_t col = -1;
                if (pugi::xml_node p = child(f, "patternFill")) {
                    std::string pt = attr(p, "patternType");
                    if (pt == "solid") {
                        if (pugi::xml_node fg = child(p, "fgColor")) col = argb(fg);
                    }
                }
                fills.push_back(col);
            });
            struct BorderInfo { Side s[4]; };   // left, right, top, bottom
            std::vector<BorderInfo> borders;
            if (pugi::xml_node bs = child(root, "borders")) kids(bs, "border", [&](pugi::xml_node b) {
                BorderInfo bi;
                static const char* names[4][2] = {{"left", "start"}, {"right", "end"}, {"top", "top"}, {"bottom", "bottom"}};
                for (int k = 0; k < 4; ++k) {
                    pugi::xml_node sd = child(b, names[k][0]);
                    if (!sd) sd = child(b, names[k][1]);
                    bi.s[k].kind = (uint8_t)borderKind(attr(sd, "style"));
                    if (!bi.s[k].kind) continue;
                    if (pugi::xml_node c = child(sd, "color")) { int64_t col = argb(c); bi.s[k].color = col <= 0 ? -1 : col; }
                }
                borders.push_back(bi);
            });
            float baseSize = fonts.empty() ? 11 : fonts[0].size;
            std::string baseFont = fonts.empty() ? "" : fonts[0].name;
            if (pugi::xml_node xfs = child(root, "cellXfs")) kids(xfs, "xf", [&](pugi::xml_node x) {
                Style s;
                int fid = atoi(attr(x, "fontId")), flid = atoi(attr(x, "fillId"));
                if (fid >= 0 && fid < (int)fonts.size()) {
                    const FontInfo& fi = fonts[(size_t)fid];
                    s.bold = fi.b; s.italic = fi.i; s.underline = fi.u; s.strike = fi.s;
                    s.color = fi.color == 0 ? -1 : fi.color;
                    if (fi.size != baseSize) s.size = fi.size;
                    if (fi.name != baseFont) s.font = fi.name;
                }
                if (flid >= 0 && flid < (int)fills.size()) s.fill = fills[(size_t)flid];
                int bid = atoi(attr(x, "borderId"));
                if (bid > 0 && bid < (int)borders.size()) {
                    const BorderInfo& bi = borders[(size_t)bid];
                    s.bL = bi.s[0]; s.bR = bi.s[1]; s.bT = bi.s[2]; s.bB = bi.s[3];
                }
                int nid = atoi(attr(x, "numFmtId"));
                s.numFmt = nid;
                auto it = codes.find(nid);
                if (it != codes.end()) s.fmtCode = it->second;
                if (pugi::xml_node al = child(x, "alignment")) {
                    std::string h = attr(al, "horizontal"), v = attr(al, "vertical");
                    s.align = h == "left" ? 1 : h == "center" || h == "centerContinuous" ? 2 : h == "right" ? 3 : 0;
                    s.valign = v == "center" ? 1 : v == "top" ? 2 : 0;
                    std::string w = attr(al, "wrapText");
                    s.wrap = w == "1" || w == "true";
                }
                xfMap.push_back(wb.styleId(s));
            });
        }
    }
    if (xfMap.empty()) xfMap.push_back(0);

    // sheets
    pugi::xml_node sheetsNode = child(wroot, "sheets");
    size_t totalCells = 0;
    kids(sheetsNode, "sheet", [&](pugi::xml_node sn) {
        Sheet sh;
        sh.name = attr(sn, "name");
        std::string st = attr(sn, "state");
        sh.hidden = st == "hidden" || st == "veryHidden";
        std::string target = rels.target[attr(sn, "id")];
        if (target.empty()) return;
        std::string path = resolve("xl/workbook.xml", target);
        pugi::xml_document sx;
        if (!loadXml(data, path, sx)) { wb.sheets.push_back(std::move(sh)); return; }
        pugi::xml_node root = sx.document_element();
        if (child(root, "conditionalFormatting")) wb.lost.push_back("condformats");
        if (child(root, "dataValidations")) wb.lost.push_back("validation");
        if (child(root, "drawing")) wb.lost.push_back("pictures");
        if (pugi::xml_node fp = child(root, "sheetFormatPr")) {
            if (*attr(fp, "defaultRowHeight")) sh.defRowH = (float)atof(attr(fp, "defaultRowHeight"));
            if (*attr(fp, "defaultColWidth")) sh.defColW = (float)atof(attr(fp, "defaultColWidth"));
            else if (*attr(fp, "baseColWidth")) sh.defColW = (float)atof(attr(fp, "baseColWidth")) + 0.71f;
        }
        if (pugi::xml_node views = child(root, "sheetViews"))
            if (pugi::xml_node v = child(views, "sheetView"))
                if (pugi::xml_node pane = child(v, "pane")) {
                    std::string state = attr(pane, "state");
                    if (state == "frozen" || state == "frozenSplit") {
                        sh.freezeCols = std::max(0, atoi(attr(pane, "xSplit")));
                        sh.freezeRows = std::max(0, atoi(attr(pane, "ySplit")));
                    }
                }
        if (pugi::xml_node cols = child(root, "cols")) kids(cols, "col", [&](pugi::xml_node c) {
            int a = atoi(attr(c, "min")) - 1, b = atoi(attr(c, "max")) - 1;
            float w = (float)atof(attr(c, "width"));
            std::string hid = attr(c, "hidden");
            if (hid == "1" || hid == "true") w = 0;
            if (a < 0 || b < a) return;
            b = std::min(b, kMaxCols - 1);
            if (b - a > 200) return;   // a style for whole column blocks; the default width stays
            for (int i = a; i <= b; ++i) sh.colW[i] = w;
        });
        struct Shared { std::string f; int r, c; };
        std::map<std::string, Shared> shared;
        std::set<int> rowsWithHeight;
        if (pugi::xml_node sd = child(root, "sheetData")) {
            int rowAuto = 0;
            kids(sd, "row", [&](pugi::xml_node rn) {
                int r = *attr(rn, "r") ? atoi(attr(rn, "r")) - 1 : rowAuto;
                rowAuto = r + 1;
                if (r < 0 || r >= kMaxRows) return;
                std::string ch = attr(rn, "customHeight"), hid = attr(rn, "hidden");
                if (*attr(rn, "ht")) {
                    float ht = (float)atof(attr(rn, "ht"));
                    rowsWithHeight.insert(r);
                    if (ch == "1" || ch == "true") sh.rowH[r] = ht;
                    // a height the program fitted to the text (large type, wrapped lines): kept, and still automatic
                    else if (ht > 0 && std::fabs(ht - sh.defRowH) > 0.3f) { sh.rowH[r] = ht; sh.autoRows.insert(r); }
                }
                if (hid == "1" || hid == "true") sh.rowH[r] = 0;
                int colAuto = 0;
                kids(rn, "c", [&](pugi::xml_node cn) {
                    if (totalCells > 3000000) return;
                    int rr = r, cc = colAuto;
                    if (*attr(cn, "r")) { if (!parseCellName(attr(cn, "r"), rr, cc)) return; }
                    colAuto = cc + 1;
                    Cell cell;
                    int s = atoi(attr(cn, "s"));
                    if (s >= 0 && s < (int)xfMap.size()) cell.style = xfMap[(size_t)s];
                    std::string t = attr(cn, "t");
                    pugi::xml_node v = child(cn, "v");
                    std::string vs = v ? v.text().get() : "";
                    if (t == "s") {
                        size_t i = (size_t)atoll(vs.c_str());
                        cell.type = VType::Str;
                        cell.str = i < sst.size() ? sst[i] : "";
                    } else if (t == "inlineStr") {
                        cell.type = VType::Str;
                        if (pugi::xml_node is2 = child(cn, "is")) cell.str = richText(is2);
                    } else if (t == "str") {
                        cell.type = VType::Str;
                        cell.str = unescapeX(vs);
                    } else if (t == "b") {
                        cell.type = VType::Bool;
                        cell.num = atoi(vs.c_str()) != 0;
                    } else if (t == "e") {
                        cell.type = VType::Err;
                        cell.str = vs;
                    } else if (!vs.empty()) {
                        cell.type = VType::Num;
                        cell.num = std::strtod(vs.c_str(), nullptr);
                        if (wb.date1904) {
                            // dates move to the 1900 system so the model has one calendar
                            const Style& stl = wb.styles[cell.style];
                            std::string code = !stl.fmtCode.empty() ? stl.fmtCode : builtinCode(stl.numFmt);
                            if (!code.empty() && isDateCode(code)) cell.num += 1462;
                        }
                    }
                    if (pugi::xml_node f = child(cn, "f")) {
                        std::string ft = attr(f, "t");
                        std::string text = f.text().get();
                        if (ft == "shared") {
                            std::string si = attr(f, "si");
                            if (!text.empty()) shared[si] = {text, rr, cc};
                            else {
                                auto it = shared.find(si);
                                if (it != shared.end()) text = shiftFormula(it->second.f, rr - it->second.r, cc - it->second.c);
                            }
                        } else if (ft == "array" || ft == "dataTable") {
                            text.clear();   // keep the value only
                        }
                        if (!text.empty()) {
                            cell.formula = text;
                            cell.keepCached = true;
                            if (cell.type == VType::Empty) { cell.type = VType::Num; cell.num = 0; }
                        }
                    }
                    if (cell.type == VType::Empty && cell.style == 0) return;
                    sh.cells[key(rr, cc)] = std::move(cell);
                    ++totalCells;
                });
            });
        }
        // A file that names no row heights (written by a library, not by Excel) leaves them to the reader: rows
        // with type larger than the default get the height Excel would give them, so the text is not cut.
        for (auto& [k, c] : sh.cells) {
            int r = keyRow(k);
            if (rowsWithHeight.count(r) || c.type == VType::Empty) continue;
            float size = wb.styles[c.style].size;
            if (size <= 11.5f) continue;
            float need = std::round(size * 1.3125f * 4) / 4;
            auto it = sh.rowH.find(r);
            if (it != sh.rowH.end() && (!sh.autoRows.count(r) || it->second >= need)) continue;
            sh.rowH[r] = need;
            sh.autoRows.insert(r);
        }
        if (pugi::xml_node mc = child(root, "mergeCells")) kids(mc, "mergeCell", [&](pugi::xml_node m) {
            std::string ref = attr(m, "ref");
            size_t colon = ref.find(':');
            if (colon == std::string::npos) return;
            Range rg;
            if (!parseCellName(ref.substr(0, colon), rg.r0, rg.c0) || !parseCellName(ref.substr(colon + 1), rg.r1, rg.c1)) return;
            if (rg.r1 < rg.r0) std::swap(rg.r0, rg.r1);
            if (rg.c1 < rg.c0) std::swap(rg.c0, rg.c1);
            sh.merges.push_back(rg);
        });
        wb.sheets.push_back(std::move(sh));
    });
    if (totalCells > 3000000) { res.error = "toolarge"; return res; }
    if (wb.sheets.empty()) { res.error = "corrupt"; return res; }
    if (pugi::xml_node bv = child(wroot, "bookViews"))
        if (pugi::xml_node v = child(bv, "workbookView")) wb.active = std::clamp(atoi(attr(v, "activeTab")), 0, (int)wb.sheets.size() - 1);
    std::sort(wb.lost.begin(), wb.lost.end());
    wb.lost.erase(std::unique(wb.lost.begin(), wb.lost.end()), wb.lost.end());
    // formulas we can compute are computed again; the rest keep their stored results
    for (auto& sh : wb.sheets)
        for (auto& [k, c] : sh.cells)
            if (!c.formula.empty()) {
                bool allKnown = true;
                // a quick scan of function names
                const std::string& f = c.formula;
                for (size_t i = 0; i < f.size(); ++i) {
                    if (f[i] == '"') { size_t e = f.find('"', i + 1); if (e == std::string::npos) break; i = e; continue; }
                    if (f[i] == '(' && i > 0) {
                        size_t b = i;
                        while (b > 0 && (isalnum((unsigned char)f[b - 1]) || f[b - 1] == '.' || f[b - 1] == '_')) --b;
                        std::string nm = f.substr(b, i - b);
                        for (auto& ch : nm) ch = (char)toupper((unsigned char)ch);
                        if (nm.rfind("_XLFN.", 0) == 0) nm = nm.substr(6);
                        if (!nm.empty() && !knownFunction(nm)) { allKnown = false; break; }
                    }
                }
                // names and structured references ([@Col], Table1[...]) we do not resolve
                if (f.find('[') != std::string::npos) allKnown = false;
                c.keepCached = !allKnown;
            }
    wb.recalc();
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------- XLSX writing

static std::string colorHex(int64_t c) {
    char b[16];
    snprintf(b, sizeof b, "FF%06X", (unsigned)(c & 0xFFFFFF));
    return b;
}

static std::string numText(double v) {
    char b[40];
    snprintf(b, sizeof b, "%.17g", v);
    // shortest form that reads back the same
    for (int p = 1; p <= 17; ++p) {
        char t[40];
        snprintf(t, sizeof t, "%.*g", p, v);
        // 30 is written as 30, not as 3e+01: every reader takes the plain form
        bool plain = std::fabs(v) < 1e15 && (v == 0 || std::fabs(v) >= 1e-5);
        if (plain && strchr(t, 'e')) continue;
        if (std::strtod(t, nullptr) == v) return t;
    }
    return b;
}

Bytes writeXlsx(const Workbook& wb) {
    std::vector<fmt::ZipEntry> z;
    size_t n = wb.sheets.size();
    std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>";
    for (size_t i = 0; i < n; ++i)
        ct += "<Override PartName=\"/xl/worksheets/sheet" + std::to_string(i + 1) +
              ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>";
    ct += "</Types>";
    z.push_back({"[Content_Types].xml", ct});
    z.push_back({"_rels/.rels",
                 "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                 "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                 "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
                 "</Relationships>"});
    std::string w =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<workbookPr/><bookViews><workbookView activeTab=\"" + std::to_string(std::clamp(wb.active, 0, (int)n - 1)) + "\"/></bookViews><sheets>";
    for (size_t i = 0; i < n; ++i)
        w += "<sheet name=\"" + fmt::xmlEscape(wb.sheets[i].name) + "\" sheetId=\"" + std::to_string(i + 1) + "\"" +
             (wb.sheets[i].hidden ? " state=\"hidden\"" : "") + " r:id=\"rId" + std::to_string(i + 1) + "\"/>";
    w += "</sheets><calcPr calcId=\"191029\" fullCalcOnLoad=\"1\"/></workbook>";
    z.push_back({"xl/workbook.xml", w});
    std::string wr =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    for (size_t i = 0; i < n; ++i)
        wr += "<Relationship Id=\"rId" + std::to_string(i + 1) +
              "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet" +
              std::to_string(i + 1) + ".xml\"/>";
    wr += "<Relationship Id=\"rId" + std::to_string(n + 1) + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>";
    wr += "<Relationship Id=\"rId" + std::to_string(n + 2) + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>";
    wr += "</Relationships>";
    z.push_back({"xl/_rels/workbook.xml.rels", wr});

    // styles: fonts, fills and number formats deduplicated
    std::vector<std::string> fonts{"<font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"};
    std::vector<std::string> fills{"<fill><patternFill patternType=\"none\"/></fill>", "<fill><patternFill patternType=\"gray125\"/></fill>"};
    std::vector<std::string> borders{"<border><left/><right/><top/><bottom/><diagonal/></border>"};
    std::map<std::string, int> customFmt;
    std::string xfs;
    auto findOrAdd = [](std::vector<std::string>& v, const std::string& s) {
        for (size_t i = 0; i < v.size(); ++i) if (v[i] == s) return (int)i;
        v.push_back(s);
        return (int)v.size() - 1;
    };
    for (const Style& s : wb.styles) {
        std::string f = "<font>";
        if (s.bold) f += "<b/>";
        if (s.italic) f += "<i/>";
        if (s.strike) f += "<strike/>";
        if (s.underline) f += "<u/>";
        f += "<sz val=\"" + numText(s.size > 0 ? s.size : 11) + "\"/>";
        if (s.color >= 0) f += "<color rgb=\"" + colorHex(s.color) + "\"/>";
        f += "<name val=\"" + fmt::xmlEscape(s.font.empty() ? "Calibri" : s.font) + "\"/><family val=\"2\"/></font>";
        int fid = findOrAdd(fonts, f);
        int flid = 0;
        if (s.fill >= 0)
            flid = findOrAdd(fills, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"" + colorHex(s.fill) + "\"/><bgColor indexed=\"64\"/></patternFill></fill>");
        int nf = s.numFmt;
        if (!s.fmtCode.empty() || nf >= 164) {
            std::string code = s.fmtCode.empty() ? "General" : s.fmtCode;
            auto it = customFmt.find(code);
            if (it == customFmt.end()) { int id = 164 + (int)customFmt.size(); customFmt[code] = id; nf = id; }
            else nf = it->second;
        }
        int bid = 0;
        if (s.anyBorder()) {
            auto side = [&](const char* nm, const Side& sd) {
                if (!sd.on()) return std::string("<") + nm + "/>";
                return std::string("<") + nm + " style=\"" + borderName(sd.kind) + "\">" +
                       (sd.color >= 0 ? "<color rgb=\"" + colorHex(sd.color) + "\"/>" : std::string("<color auto=\"1\"/>")) + "</" + nm + ">";
            };
            bid = findOrAdd(borders, "<border>" + side("left", s.bL) + side("right", s.bR) + side("top", s.bT) + side("bottom", s.bB) + "<diagonal/></border>");
        }
        xfs += "<xf numFmtId=\"" + std::to_string(nf) + "\" fontId=\"" + std::to_string(fid) + "\" fillId=\"" + std::to_string(flid) +
               "\" borderId=\"" + std::to_string(bid) + "\" xfId=\"0\"";
        if (bid) xfs += " applyBorder=\"1\"";
        if (nf) xfs += " applyNumberFormat=\"1\"";
        if (fid) xfs += " applyFont=\"1\"";
        if (flid) xfs += " applyFill=\"1\"";
        if (s.align || s.valign || s.wrap) {
            xfs += " applyAlignment=\"1\"><alignment";
            if (s.align) xfs += std::string(" horizontal=\"") + (s.align == 1 ? "left" : s.align == 2 ? "center" : "right") + "\"";
            if (s.valign) xfs += std::string(" vertical=\"") + (s.valign == 1 ? "center" : "top") + "\"";
            if (s.wrap) xfs += " wrapText=\"1\"";
            xfs += "/></xf>";
        } else {
            xfs += "/>";
        }
    }
    std::string st = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
    if (!customFmt.empty()) {
        st += "<numFmts count=\"" + std::to_string(customFmt.size()) + "\">";
        for (auto& [code, id] : customFmt) st += "<numFmt numFmtId=\"" + std::to_string(id) + "\" formatCode=\"" + fmt::xmlEscape(code) + "\"/>";
        st += "</numFmts>";
    }
    st += "<fonts count=\"" + std::to_string(fonts.size()) + "\">";
    for (auto& f : fonts) st += f;
    st += "</fonts><fills count=\"" + std::to_string(fills.size()) + "\">";
    for (auto& f : fills) st += f;
    st += "</fills><borders count=\"" + std::to_string(borders.size()) + "\">";
    for (auto& b : borders) st += b;
    st += "</borders>"
          "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>";
    st += "<cellXfs count=\"" + std::to_string(wb.styles.size()) + "\">" + xfs + "</cellXfs>";
    st += "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
    z.push_back({"xl/styles.xml", st});

    std::vector<std::string> sst;
    std::map<std::string, size_t> sstIdx;
    for (size_t i = 0; i < n; ++i) {
        const Sheet& sh = wb.sheets[i];
        std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">";
        x += "<sheetViews><sheetView workbookViewId=\"0\"" + std::string((int)i == wb.active ? " tabSelected=\"1\"" : "") + ">";
        if (sh.freezeRows > 0 || sh.freezeCols > 0) {
            x += "<pane";
            if (sh.freezeCols > 0) x += " xSplit=\"" + std::to_string(sh.freezeCols) + "\"";
            if (sh.freezeRows > 0) x += " ySplit=\"" + std::to_string(sh.freezeRows) + "\"";
            x += " topLeftCell=\"" + cellName(sh.freezeRows, sh.freezeCols) + "\" activePane=\"bottomRight\" state=\"frozen\"/>";
        }
        x += "</sheetView></sheetViews>";
        x += "<sheetFormatPr defaultRowHeight=\"" + numText(sh.defRowH) + "\"";
        if (std::fabs(sh.defColW - 8.43f) > 0.01f) x += " defaultColWidth=\"" + numText(sh.defColW) + "\"";
        x += "/>";
        if (!sh.colW.empty()) {
            x += "<cols>";
            for (auto& [c, wdt] : sh.colW) {
                std::string ci = std::to_string(c + 1);
                x += "<col min=\"" + ci + "\" max=\"" + ci + "\" width=\"" + numText(wdt) + "\" customWidth=\"1\"" + (wdt <= 0 ? " hidden=\"1\"" : "") + "/>";
            }
            x += "</cols>";
        }
        x += "<sheetData>";
        int curRow = -1;
        auto openRow = [&](int r) {
            x += "<row r=\"" + std::to_string(r + 1) + "\"";
            auto it = sh.rowH.find(r);
            if (it != sh.rowH.end()) {
                if (it->second <= 0) x += " hidden=\"1\"";
                else x += " ht=\"" + numText(it->second) + "\"" + (sh.autoRows.count(r) ? "" : " customHeight=\"1\"");
            }
            x += ">";
        };
        // rows that only have a height still need an element
        auto rh = sh.rowH.begin();
        auto flushHeights = [&](int upTo) {
            while (rh != sh.rowH.end() && rh->first < upTo) {
                if (rh->first > curRow) { openRow(rh->first); x += "</row>"; }
                ++rh;
            }
        };
        for (auto& [k, c] : sh.cells) {
            int r = keyRow(k), col = keyCol(k);
            if (r != curRow) {
                if (curRow >= 0) x += "</row>";
                flushHeights(r);
                if (rh != sh.rowH.end() && rh->first == r) ++rh;
                openRow(r);
                curRow = r;
            }
            x += "<c r=\"" + cellName(r, col) + "\"";
            if (c.style) x += " s=\"" + std::to_string(c.style) + "\"";
            std::string fpart = c.formula.empty() ? "" : "<f>" + fmt::xmlEscape(c.formula) + "</f>";
            switch (c.type) {
                case VType::Empty: x += fpart.empty() ? "/>" : ">" + fpart + "</c>"; break;
                case VType::Num: x += ">" + fpart + "<v>" + numText(c.num) + "</v></c>"; break;
                case VType::Bool: x += " t=\"b\">" + fpart + "<v>" + (c.num != 0 ? "1" : "0") + "</v></c>"; break;
                case VType::Err: x += " t=\"e\">" + fpart + "<v>" + fmt::xmlEscape(c.str) + "</v></c>"; break;
                case VType::Str:
                    if (!fpart.empty()) x += " t=\"str\">" + fpart + "<v>" + fmt::xmlEscape(c.str) + "</v></c>";
                    else {
                        auto it = sstIdx.find(c.str);
                        size_t id;
                        if (it == sstIdx.end()) { id = sst.size(); sstIdx[c.str] = id; sst.push_back(c.str); }
                        else id = it->second;
                        x += " t=\"s\"><v>" + std::to_string(id) + "</v></c>";
                    }
                    break;
            }
        }
        if (curRow >= 0) x += "</row>";
        flushHeights(kMaxRows);
        x += "</sheetData>";
        if (!sh.merges.empty()) {
            x += "<mergeCells count=\"" + std::to_string(sh.merges.size()) + "\">";
            for (auto& m : sh.merges) x += "<mergeCell ref=\"" + cellName(m.r0, m.c0) + ":" + cellName(m.r1, m.c1) + "\"/>";
            x += "</mergeCells>";
        }
        x += "<pageMargins left=\"0.7\" right=\"0.7\" top=\"0.75\" bottom=\"0.75\" header=\"0.3\" footer=\"0.3\"/></worksheet>";
        z.push_back({"xl/worksheets/sheet" + std::to_string(i + 1) + ".xml", x});
    }
    std::string ss = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"" +
                     std::to_string(sst.size()) + "\" uniqueCount=\"" + std::to_string(sst.size()) + "\">";
    for (auto& s : sst) {
        bool keep = !s.empty() && (s.front() == ' ' || s.back() == ' ' || s.find('\n') != std::string::npos);
        ss += keep ? "<si><t xml:space=\"preserve\">" : "<si><t>";
        ss += fmt::xmlEscape(s) + "</t></si>";
    }
    ss += "</sst>";
    z.push_back({"xl/sharedStrings.xml", ss});
    return fmt::zipWrite(z);
}

// ---------------------------------------------------------------- CSV

LoadResult readCsv(const Bytes& data, Workbook& wb, const std::string& ext) {
    LoadResult res;
    wb = Workbook{};
    fmt::Encoding enc = fmt::detectEncoding(data);
    wb.csvEncoding = fmt::encodingKey(enc);
    std::string s = utf8Of(fmt::decode(data, enc));
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s = s.substr(3);
    // "sep=;" first line written by Excel
    int delim = 0;
    if (s.rfind("sep=", 0) == 0 && s.size() > 4) {
        delim = (unsigned char)s[4];
        size_t nl = s.find('\n');
        s = nl == std::string::npos ? "" : s.substr(nl + 1);
    }
    if (!delim) {
        if (ext == "tsv" || ext == "tab") delim = '\t';
        else {
            // the separator that splits the first lines into the same number of fields
            int best = ',';
            int bestScore = -1;
            for (int cand : {',', ';', '\t', '|'}) {
                std::vector<int> counts;
                bool inQ = false;
                int cnt = 0;
                for (size_t i = 0; i < s.size() && counts.size() < 20; ++i) {
                    char c = s[i];
                    if (c == '"') inQ = !inQ;
                    else if (!inQ && c == cand) ++cnt;
                    else if (!inQ && c == '\n') { counts.push_back(cnt); cnt = 0; }
                }
                if (cnt) counts.push_back(cnt);
                if (counts.empty() || counts[0] == 0) continue;
                int same = 0;
                for (int k : counts) if (k == counts[0]) ++same;
                int score = same * 100 + counts[0];
                if (score > bestScore) { bestScore = score; best = cand; }
            }
            delim = best;
        }
    }
    wb.csvDelimiter = delim;
    wb.csvDecimalComma = delim == ';';
    Sheet sh;
    sh.name = "Sheet1";
    int r = 0, c = 0;
    std::string field;
    bool inQ = false, quoted = false;
    size_t total = 0;
    int widest = 0;
    auto put = [&]() {
        if (!field.empty() || quoted) {
            Cell cell;
            if (quoted) { cell.type = VType::Str; cell.str = field; }
            else {
                int fmtId = parseInput(field, cell, wb.csvDecimalComma);
                if (!cell.formula.empty()) {
                    cell.keepCached = false;
                } else if (fmtId > 0) {
                    Style st;
                    st.numFmt = fmtId;
                    cell.style = wb.styleId(st);
                }
            }
            if (r < kMaxRows && c < kMaxCols) sh.cells[key(r, c)] = std::move(cell);
            ++total;
        }
        field.clear();
        quoted = false;
        widest = std::max(widest, c + 1);
    };
    for (size_t i = 0; i < s.size(); ++i) {
        char ch = s[i];
        if (inQ) {
            if (ch == '"') {
                if (i + 1 < s.size() && s[i + 1] == '"') { field += '"'; ++i; }
                else inQ = false;
            } else field += ch;
            continue;
        }
        if (ch == '"' && field.empty()) { inQ = true; quoted = true; continue; }
        if (ch == delim) { put(); ++c; continue; }
        if (ch == '\r') continue;
        if (ch == '\n') { put(); ++r; c = 0; if (total > 3000000) break; continue; }
        field += ch;
    }
    if (!field.empty() || quoted || c > 0) put();
    if (total > 3000000) { res.error = "toolarge"; return res; }
    // columns wide enough for their text, as a spreadsheet app would show a CSV
    std::map<int, size_t> longest;
    for (auto& [k, cell] : sh.cells) {
        size_t len = cell.type == VType::Str ? fromUtf8(cell.str).size() : 10;
        size_t& L = longest[keyCol(k)];
        L = std::max(L, len);
    }
    for (auto& [col, len] : longest)
        if (len > 9) sh.colW[col] = std::min(60.0f, (float)len + 1.5f);
    wb.sheets.push_back(std::move(sh));
    wb.recalc();
    res.ok = true;
    return res;
}

Bytes writeCsv(const Workbook& wb, int sheet) {
    std::string out;
    if (sheet < 0 || sheet >= (int)wb.sheets.size()) return {};
    const Sheet& sh = wb.sheets[(size_t)sheet];
    char delim = (char)wb.csvDelimiter;
    char dec = wb.csvDecimalComma ? ',' : '.';
    int rows = sh.usedRows(), cols = sh.usedCols();
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            if (c) out += delim;
            const Cell* cell = sh.at(r, c);
            if (!cell) continue;
            std::string v;
            // a formula goes out as its result, as Excel does: CSV readers do not share one formula language
            if (cell->type == VType::Num) {
                const Style& st = cell->style < wb.styles.size() ? wb.styles[cell->style] : wb.styles[0];
                std::string code = st.fmtCode.empty() ? builtinCode(st.numFmt) : st.fmtCode;
                if (!code.empty() && isDateCode(code)) v = display(wb, *cell, dec);
                else {
                    char b[40];
                    snprintf(b, sizeof b, "%.15g", cell->num);
                    v = b;
                    if (dec != '.') std::replace(v.begin(), v.end(), '.', dec);
                }
            } else v = display(wb, *cell, dec);
            bool q = v.find(delim) != std::string::npos || v.find('"') != std::string::npos || v.find('\n') != std::string::npos ||
                     v.find('\r') != std::string::npos || (!v.empty() && (v.front() == ' ' || v.back() == ' '));
            if (cell->type == VType::Str && !v.empty() && v[0] == '=') q = true;
            if (q) {
                std::string e = "\"";
                for (char ch : v) { if (ch == '"') e += '"'; e += ch; }
                e += '"';
                v = e;
            }
            out += v;
        }
        out += "\r\n";
    }
    // written back in the encoding it came in; a new file gets UTF-8 with a BOM so Excel reads Cyrillic
    fmt::Encoding enc = fmt::Encoding::Utf8Bom;
    for (auto e : {fmt::Encoding::Utf8, fmt::Encoding::Utf8Bom, fmt::Encoding::Utf16Le, fmt::Encoding::Cp1251})
        if (wb.csvEncoding == fmt::encodingKey(e)) enc = e;
    Bytes b;
    if (!fmt::encode(textOf(out), enc, b)) {
        b.clear();
        fmt::encode(textOf(out), fmt::Encoding::Utf8Bom, b);
    }
    return b;
}

}  // namespace sc::sheet
