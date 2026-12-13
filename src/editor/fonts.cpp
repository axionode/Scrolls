#include "editor/fonts.h"

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace sc::editor {

Fonts& fonts() {
    static Fonts f;
    static bool inited = false;
    if (!inited) { inited = true; f.init(); }
    return f;
}

bool Fonts::init() {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                   reinterpret_cast<IUnknown**>(factory_.GetAddressOf()))))
        return false;
    static_cast<IDWriteFactory*>(factory_.Get())->GetSystemFontCollection(system_.GetAddressOf(), FALSE);
    assets_ = loadFontAssets();
    for (auto& a : assets_)
        if (std::find(builtin_.begin(), builtin_.end(), a.family) == builtin_.end()) builtin_.push_back(a.family);
    std::sort(builtin_.begin(), builtin_.end());
    if (!assets_.empty() && SUCCEEDED(factory_->CreateInMemoryFontFileLoader(&loader_)) &&
        SUCCEEDED(factory_->RegisterFontFileLoader(loader_.Get()))) {
        ComPtr<IDWriteFontSetBuilder1> builder;
        if (SUCCEEDED(factory_->CreateFontSetBuilder(&builder))) {
            for (auto& a : assets_) {
                ComPtr<IDWriteFontFile> file;
                if (SUCCEEDED(loader_->CreateInMemoryFontFileReference(factory_.Get(), a.data.data(), (UINT32)a.data.size(), nullptr, &file)))
                    builder->AddFontFile(file.Get());
            }
            ComPtr<IDWriteFontSet> sys;
            if (SUCCEEDED(factory_->GetSystemFontSet(&sys))) builder->AddFontSet(sys.Get());
            ComPtr<IDWriteFontSet> set;
            if (SUCCEEDED(builder->CreateFontSet(&set))) factory_->CreateFontCollectionFromFontSet(set.Get(), &collection_);
        }
    }
    static const wchar_t* common[] = {L"Times New Roman", L"Arial", L"Calibri", L"Cambria", L"Georgia", L"Segoe UI", L"Verdana", L"Courier New"};
    for (auto* f : common) if (hasFamily(f)) systemCommon_.push_back(f);
    return true;
}

bool Fonts::isBuiltin(const std::wstring& family) const {
    return std::find(builtin_.begin(), builtin_.end(), family) != builtin_.end();
}

bool Fonts::hasFamily(const std::wstring& family) const {
    IDWriteFontCollection* c = collection();
    if (!c) return false;
    UINT32 idx = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(c->FindFamilyName(family.c_str(), &idx, &exists)) && exists;
}

std::vector<std::wstring> Fonts::allFamilies() const {
    std::vector<std::wstring> out;
    IDWriteFontCollection* c = system_.Get();
    if (!c) return out;
    UINT32 n = c->GetFontFamilyCount();
    for (UINT32 i = 0; i < n; ++i) {
        ComPtr<IDWriteFontFamily> fam;
        ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(c->GetFontFamily(i, &fam)) || FAILED(fam->GetFamilyNames(&names))) continue;
        UINT32 k = 0;
        BOOL ex = FALSE;
        names->FindLocaleName(L"en-us", &k, &ex);
        if (!ex) k = 0;
        UINT32 len = 0;
        names->GetStringLength(k, &len);
        std::wstring s(len + 1, L'\0');
        names->GetString(k, s.data(), len + 1);
        s.resize(len);
        if (!s.empty() && s[0] != L'@') out.push_back(s);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace sc::editor
