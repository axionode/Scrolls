#include "editor/assets.h"

#include <windows.h>

#include "assets_list.h"
#include "miniz.h"

namespace sc::editor {

bool loadAsset(int id, Bytes& out) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    DWORD size = SizeofResource(nullptr, r);
    const unsigned char* p = g ? static_cast<const unsigned char*>(LockResource(g)) : nullptr;
    if (!p || size < 5) return false;
    mz_ulong n = (mz_ulong)p[0] | ((mz_ulong)p[1] << 8) | ((mz_ulong)p[2] << 16) | ((mz_ulong)p[3] << 24);
    out.resize(n);
    mz_ulong got = n;
    if (mz_uncompress(out.data(), &got, p + 4, size - 4) != MZ_OK || got != n) { out.clear(); return false; }
    return true;
}

uint64_t assetSize(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r) return 0;
    HGLOBAL g = LoadResource(nullptr, r);
    const unsigned char* p = g ? static_cast<const unsigned char*>(LockResource(g)) : nullptr;
    if (!p || SizeofResource(nullptr, r) < 5) return 0;
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24);
}

std::vector<FontAsset> loadFontAssets() {
    std::vector<FontAsset> v;
#define SC_LOAD_FONT(id, fam, w, it)                  \
    {                                                 \
        FontAsset a;                                  \
        a.family = fam;                               \
        a.weight = w;                                 \
        a.italic = it != 0;                           \
        if (loadAsset(id, a.data)) v.push_back(std::move(a)); \
    }
    SC_FONT_ASSETS(SC_LOAD_FONT)
#undef SC_LOAD_FONT
    return v;
}

const std::vector<DictAsset>& dictAssets() {
    static const std::vector<DictAsset> v = {
#define SC_DICT(name, aff, dic) {name, aff, dic},
        SC_DICT_ASSETS(SC_DICT)
#undef SC_DICT
    };
    return v;
}

}  // namespace sc::editor
