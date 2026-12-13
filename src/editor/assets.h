#pragma once
// Assets compiled into the exe as zlib-compressed RCDATA (ADR-0014, ADR-0015): fonts and dictionaries.
#include <string>
#include <vector>

#include "core/base.h"

namespace sc::editor {

struct FontAsset {
    std::wstring family;
    int weight = 400;
    bool italic = false;
    Bytes data;     // decompressed TTF, kept alive for the in-memory font loader
};

// Resource ids: fonts 2000.., dictionaries 3000.. (see generated assets.rc and assets_list.h)
std::vector<FontAsset> loadFontAssets();
bool loadAsset(int resourceId, Bytes& out);   // decompresses one RCDATA resource
uint64_t assetSize(int resourceId);           // decompressed size from the resource header, without unpacking

struct DictAsset { const char* name; int affId, dicId; };
const std::vector<DictAsset>& dictAssets();

}  // namespace sc::editor
