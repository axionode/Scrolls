#pragma once
// Built-in fonts loaded from memory and merged with the system fonts into one collection (ADR-0014).
#include <windows.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "editor/assets.h"

namespace sc::editor {

class Fonts {
public:
    bool init();
    IDWriteFactory5* factory() const { return factory_.Get(); }
    IDWriteFontCollection* collection() const { return collection_ ? (IDWriteFontCollection*)collection_.Get() : system_.Get(); }
    const std::vector<std::wstring>& builtin() const { return builtin_; }
    const std::vector<std::wstring>& system() const { return systemCommon_; }
    bool isBuiltin(const std::wstring& family) const;
    bool hasFamily(const std::wstring& family) const;
    std::vector<std::wstring> allFamilies() const;
    const std::vector<FontAsset>& assets() const { return assets_; }

private:
    Microsoft::WRL::ComPtr<IDWriteFactory5> factory_;
    Microsoft::WRL::ComPtr<IDWriteInMemoryFontFileLoader> loader_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection1> collection_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> system_;
    std::vector<FontAsset> assets_;
    std::vector<std::wstring> builtin_, systemCommon_;
};

Fonts& fonts();   // process-wide, initialised lazily on first use

}  // namespace sc::editor
