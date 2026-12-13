#pragma once
// Scrolls Data folder and the library database scrolls.db (ADR-0016, SCHEMA.md).
// M0: settings and recent files. Templates, facsimiles, profiles and presets arrive with later migrations.
#include <string>
#include <vector>

#include "core/base.h"
#include "storage/sqlite.h"

namespace sc {

std::wstring exePath();
std::wstring exeDirectory();

struct RecentFile {
    std::wstring path;
    std::string format;     // docx, odt, rtf, md, txt, html, pdf, doc, scroll
    std::string openedAt;   // ISO 8601 UTC
    bool pinned = false;
};

// Templates (ADR-0011): a lossless .scroll snapshot plus group, tags and description.
struct TemplateGroup { std::string id; std::wstring name; int count = 0; };
struct TemplateTag { std::string id; std::wstring name; uint32_t color = 0x88C0D0; };
struct TemplateInfo {
    std::string id, groupId;
    std::wstring name, description;
    std::vector<std::string> tagIds;
    bool favorite = false;
    int useCount = 0;
    std::string createdAt, updatedAt, lastUsedAt;
};

// Facsimiles (ADR-0012): a processed PNG with transparency, a name and the size it is placed at.
struct FacsimileInfo {
    std::string id;
    std::wstring name;
    Bytes png;
    double wMm = 40, hMm = 20;
    int useCount = 0;
    std::string createdAt, lastUsedAt;
};

class Library {
public:
    // Resolves the data folder (next to the exe, or %LOCALAPPDATA%\Scrolls when that is not writable),
    // creates it and opens or migrates scrolls.db.
    Status open();
    void close() { db_.close(); }

    const std::wstring& dataDir() const { return dir_; }
    bool portable() const { return portable_; }
    int schemaVersion() { return db_.userVersion(); }

    std::string kv(const std::string& key, const std::string& def = {});
    void setKv(const std::string& key, const std::string& value);
    int kvInt(const std::string& key, int def);
    void setKvInt(const std::string& key, int value);

    void addRecent(const std::wstring& path);
    std::vector<RecentFile> recent(int limit = 12);
    void removeRecent(const std::wstring& path);
    void clearRecent();

    // templates
    std::vector<TemplateGroup> templateGroups();
    std::string ensureGroup(const std::wstring& name);          // "" for an empty name (no group)
    std::vector<TemplateTag> templateTags();
    std::string ensureTag(const std::wstring& name);
    std::vector<TemplateInfo> templates();
    bool saveTemplate(TemplateInfo& t, const Bytes& snapshot);   // new when t.id is empty
    bool updateTemplateSnapshot(const std::string& id, const Bytes& snapshot);
    bool templateSnapshot(const std::string& id, Bytes& out);
    void markTemplateUsed(const std::string& id);
    void setTemplateFavorite(const std::string& id, bool fav);
    void deleteTemplate(const std::string& id);
    bool templateNameTaken(const std::wstring& name, const std::string& groupId, const std::string& exceptId);

    // facsimiles
    std::vector<FacsimileInfo> facsimiles();
    bool saveFacsimile(FacsimileInfo& f);                         // new when f.id is empty
    void renameFacsimile(const std::string& id, const std::wstring& name);
    void markFacsimileUsed(const std::string& id);
    void deleteFacsimile(const std::string& id);

    Db& db() { return db_; }

private:
    bool migrate();
    Db db_;
    std::wstring dir_;
    bool portable_ = true;
};

std::string formatOfPath(const std::wstring& path);  // by extension (content sniffing arrives with formats, ADR-0009)
std::string nowIsoUtc();

}  // namespace sc
