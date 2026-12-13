#pragma once
// Windows integration without an installer or admin rights (ADR-0018): Start menu and desktop shortcuts,
// "Open in Scrolls" in the context menu, "Open with" registration and file type associations, all under HKCU.
#include <string>
#include <vector>

namespace sc::integ {

struct ExtInfo { const wchar_t* ext; bool recommended; };
const std::vector<ExtInfo>& extensions();      // .docx .dotx .doc .odt .rtf .md .txt .html .htm .pdf .scroll

struct State {
    bool startMenu = false, desktop = false, contextMenu = false;
    std::vector<std::wstring> associated;      // extensions with our ProgID
    std::wstring exe;                          // exe path the registrations point to ("" when none)
};
State query();

bool setStartMenu(bool on);
bool setDesktop(bool on);
bool setContextMenu(bool on, const std::vector<std::wstring>& exts, const std::wstring& label);
bool setAssociations(const std::vector<std::wstring>& exts);   // exactly this set; also registers "Open with"
void removeAll();
void openDefaultApps();
bool movedSinceRegistration();                 // registrations point to another exe path

}  // namespace sc::integ
