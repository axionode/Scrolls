#include "services/integration.h"

#include <windows.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>

#include "services/library.h"

namespace sc::integ {

namespace {

const wchar_t* kAppId = L"Axionode.Scrolls";
// PKEY_AppUserModel_ID, spelled out so no extra import library is needed
const PROPERTYKEY kAppIdKey = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
const wchar_t* kClasses = L"Software\\Classes\\";
const wchar_t* kCaps = L"Software\\Axionode\\Scrolls\\Capabilities";
const wchar_t* kVerb = L"Scrolls.Open";

bool setStr(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
bool keyExists(const std::wstring& key) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}
std::wstring getStr(const std::wstring& key, const wchar_t* name) {
    wchar_t buf[2048];
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return {};
    return buf;
}
bool valueExists(const std::wstring& key, const wchar_t* name) {
    return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}
void delTree(const std::wstring& key) { RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()); RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str()); }
void delValue(const std::wstring& key, const wchar_t* name) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &h) != ERROR_SUCCESS) return;
    RegDeleteValueW(h, name);
    RegCloseKey(h);
}
void notify() { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }

std::wstring command() { return L"\"" + exePath() + L"\" \"%1\""; }
std::wstring icon() { return L"\"" + exePath() + L"\",0"; }

std::wstring knownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) { out = p; CoTaskMemFree(p); }
    return out;
}
std::wstring linkPath(bool startMenu) { return knownFolder(startMenu ? FOLDERID_Programs : FOLDERID_Desktop) + L"\\Scrolls.lnk"; }

bool makeLink(const std::wstring& path) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
    std::wstring exe = exePath();
    sl->SetPath(exe.c_str());
    sl->SetWorkingDirectory(exeDirectory().c_str());
    sl->SetIconLocation(exe.c_str(), 0);
    sl->SetDescription(L"Scrolls");
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&ps)))) {
        PROPVARIANT pv;
        if (SUCCEEDED(InitPropVariantFromString(kAppId, &pv))) {
            ps->SetValue(kAppIdKey, pv);
            ps->Commit();
            PropVariantClear(&pv);
        }
        ps->Release();
    }
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        ok = SUCCEEDED(pf->Save(path.c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return ok;
}

std::wstring typeName(const std::wstring& ext) {
    static const std::pair<const wchar_t*, const wchar_t*> names[] = {
        {L".docx", L"Word document"}, {L".dotx", L"Word template"}, {L".doc", L"Word 97-2003 document"}, {L".odt", L"OpenDocument text"},
        {L".rtf", L"Rich Text document"}, {L".md", L"Markdown document"}, {L".txt", L"Text document"}, {L".html", L"HTML page"},
        {L".htm", L"HTML page"}, {L".pdf", L"PDF document"}, {L".scroll", L"Scrolls document"}};
    for (auto& [e, n] : names) if (ext == e) return n;
    return L"Document";
}

void registerApplication(const std::vector<std::wstring>& exts) {
    std::wstring app = std::wstring(kClasses) + L"Applications\\Scrolls.exe";
    setStr(app, L"FriendlyAppName", L"Scrolls");
    setStr(app + L"\\shell\\open\\command", nullptr, command());
    setStr(app + L"\\DefaultIcon", nullptr, icon());
    delTree(app + L"\\SupportedTypes");
    for (auto& e : extensions()) setStr(app + L"\\SupportedTypes", e.ext, L"");
    setStr(kCaps, L"ApplicationName", L"Scrolls");
    setStr(kCaps, L"ApplicationDescription", L"Scrolls: documents without the clutter");
    delTree(std::wstring(kCaps) + L"\\FileAssociations");
    for (auto& e : exts) setStr(std::wstring(kCaps) + L"\\FileAssociations", e.c_str(), L"Scrolls" + e);
    setStr(L"Software\\RegisteredApplications", L"Scrolls", kCaps);
    setStr(L"Software\\Axionode\\Scrolls", L"ExePath", exePath());
}

}  // namespace

const std::vector<ExtInfo>& extensions() {
    static const std::vector<ExtInfo> v = {{L".docx", true}, {L".dotx", false}, {L".doc", false}, {L".odt", true},  {L".rtf", true}, {L".md", true},
                                           {L".txt", true},  {L".html", false}, {L".htm", false}, {L".pdf", false}, {L".scroll", true}};
    return v;
}

State query() {
    State s;
    s.startMenu = GetFileAttributesW(linkPath(true).c_str()) != INVALID_FILE_ATTRIBUTES;
    s.desktop = GetFileAttributesW(linkPath(false).c_str()) != INVALID_FILE_ATTRIBUTES;
    bool anyVerb = false;
    for (auto& e : extensions()) {
        std::wstring ext = e.ext;
        if (keyExists(std::wstring(kClasses) + L"SystemFileAssociations\\" + ext + L"\\shell\\" + kVerb)) anyVerb = true;
        if (keyExists(std::wstring(kClasses) + L"Scrolls" + ext) && valueExists(std::wstring(kClasses) + ext + L"\\OpenWithProgids", (L"Scrolls" + ext).c_str()))
            s.associated.push_back(ext);
    }
    s.contextMenu = anyVerb;
    s.exe = getStr(L"Software\\Axionode\\Scrolls", L"ExePath");
    return s;
}

bool setStartMenu(bool on) {
    std::wstring p = linkPath(true);
    if (!on) { DeleteFileW(p.c_str()); return true; }
    return makeLink(p);
}

bool setDesktop(bool on) {
    std::wstring p = linkPath(false);
    if (!on) { DeleteFileW(p.c_str()); return true; }
    return makeLink(p);
}

bool setContextMenu(bool on, const std::vector<std::wstring>& exts, const std::wstring& label) {
    bool ok = true;
    for (auto& e : extensions()) {
        std::wstring key = std::wstring(kClasses) + L"SystemFileAssociations\\" + e.ext + L"\\shell\\" + kVerb;
        bool want = on && (exts.empty() || std::find(exts.begin(), exts.end(), e.ext) != exts.end());
        if (!want) { delTree(key); continue; }
        ok &= setStr(key, nullptr, label);
        ok &= setStr(key, L"MUIVerb", label);
        ok &= setStr(key, L"Icon", icon());
        ok &= setStr(key + L"\\command", nullptr, command());
    }
    if (on) setStr(L"Software\\Axionode\\Scrolls", L"ExePath", exePath());
    notify();
    return ok;
}

bool setAssociations(const std::vector<std::wstring>& exts) {
    bool ok = true;
    for (auto& e : extensions()) {
        std::wstring ext = e.ext, prog = L"Scrolls" + ext;
        bool want = std::find(exts.begin(), exts.end(), ext) != exts.end();
        if (!want) {
            delTree(std::wstring(kClasses) + prog);
            delValue(std::wstring(kClasses) + ext + L"\\OpenWithProgids", prog.c_str());
            continue;
        }
        std::wstring pk = std::wstring(kClasses) + prog;
        ok &= setStr(pk, nullptr, typeName(ext) + L" (Scrolls)");
        ok &= setStr(pk + L"\\DefaultIcon", nullptr, icon());
        ok &= setStr(pk + L"\\shell\\open\\command", nullptr, command());
        ok &= RegSetKeyValueW(HKEY_CURRENT_USER, (std::wstring(kClasses) + ext + L"\\OpenWithProgids").c_str(), prog.c_str(), REG_NONE, nullptr, 0) == ERROR_SUCCESS;
    }
    registerApplication(exts);
    notify();
    return ok;
}

void removeAll() {
    setStartMenu(false);
    setDesktop(false);
    setContextMenu(false, {}, L"");
    setAssociations({});
    delTree(std::wstring(kClasses) + L"Applications\\Scrolls.exe");
    delValue(L"Software\\RegisteredApplications", L"Scrolls");
    delTree(L"Software\\Axionode\\Scrolls");
    notify();
}

void openDefaultApps() {
    // Windows 11 opens the Scrolls page directly; Windows 10 shows the general list
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=Scrolls", nullptr, nullptr, SW_SHOWNORMAL) <= 32)
        ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
}

bool movedSinceRegistration() {
    std::wstring reg = getStr(L"Software\\Axionode\\Scrolls", L"ExePath");
    return !reg.empty() && lstrcmpiW(reg.c_str(), exePath().c_str()) != 0;
}

}  // namespace sc::integ
