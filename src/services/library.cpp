#include "services/library.h"
#include "services/session.h"

#include <windows.h>
#include <shlobj.h>

#include <ctime>

#include "core/text.h"

namespace sc {

std::wstring exePath() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return std::wstring(buf, n);
}

std::wstring exeDirectory() {
    std::wstring p = exePath();
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"." : p.substr(0, s);
}

std::string nowIsoUtc() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::string formatOfPath(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return "txt";
    std::wstring e = lower(path.substr(dot + 1));
    if (e == L"docx" || e == L"dotx" || e == L"docm") return "docx";
    if (e == L"odt" || e == L"ott") return "odt";
    if (e == L"md" || e == L"markdown") return "md";
    if (e == L"htm" || e == L"html") return "html";
    if (e == L"rtf" || e == L"doc" || e == L"pdf" || e == L"scroll" || e == L"xlsx" || e == L"csv") return toUtf8(e);
    if (e == L"xlsm") return "xlsx";
    if (e == L"tsv") return "csv";
    return "txt";
}

static bool writableDir(const std::wstring& dir) {
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring probe = dir + L"\\.write-test";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

Status Library::open() {
    dir_ = exeDirectory() + L"\\Scrolls Data";
    portable_ = true;
    if (!writableDir(dir_)) {
        PWSTR la = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &la))) return Status::fail(Ec::Io, "no data folder");
        dir_ = std::wstring(la) + L"\\Scrolls";
        CoTaskMemFree(la);
        portable_ = false;
        if (!writableDir(dir_)) return Status::fail(Ec::Io, "data folder not writable");
    }
    for (const wchar_t* sub : {L"\\recovery", L"\\dict", L"\\logs", L"\\backup"}) CreateDirectoryW((dir_ + sub).c_str(), nullptr);
    Status s = db_.open(dir_ + L"\\scrolls.db", nullptr, true);
    if (!s) return s;
    if (!migrate()) return Status::fail(Ec::Corrupt, db_.lastError());
    return {};
}

bool Library::migrate() {
    int v = db_.userVersion();
    if (v > 3) return false;  // written by a newer Scrolls
    if (v < 1) {
        Tx tx(db_);
        bool ok = db_.exec("CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL)") &&
                  db_.exec("CREATE TABLE IF NOT EXISTS recent_files (path TEXT PRIMARY KEY, format TEXT, opened_at TEXT NOT NULL,"
                           " pinned INTEGER NOT NULL DEFAULT 0)");
        if (!ok || !tx.commit()) return false;
        db_.setUserVersion(1);
        v = 1;
    }
    if (v < 2) {
        // templates, groups and tags (ADR-0011, SCHEMA.md)
        Tx tx(db_);
        bool ok = db_.exec("CREATE TABLE IF NOT EXISTS template_groups (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, sort INTEGER NOT NULL)") &&
                  db_.exec("CREATE TABLE IF NOT EXISTS tags (id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE, color INTEGER NOT NULL)") &&
                  db_.exec("CREATE TABLE IF NOT EXISTS templates (id TEXT PRIMARY KEY, name TEXT NOT NULL,"
                           " group_id TEXT REFERENCES template_groups(id) ON DELETE SET NULL, description TEXT, snapshot BLOB NOT NULL,"
                           " thumbnail BLOB, meta_preset TEXT, favorite INTEGER NOT NULL DEFAULT 0, use_count INTEGER NOT NULL DEFAULT 0,"
                           " created_at TEXT NOT NULL, updated_at TEXT NOT NULL, last_used_at TEXT)") &&
                  db_.exec("CREATE TABLE IF NOT EXISTS template_tags (template_id TEXT REFERENCES templates(id) ON DELETE CASCADE,"
                           " tag_id TEXT REFERENCES tags(id) ON DELETE CASCADE, PRIMARY KEY (template_id, tag_id))");
        if (!ok || !tx.commit()) return false;
        db_.setUserVersion(2);
        v = 2;
    }
    if (v < 3) {
        // facsimile library (ADR-0012)
        Tx tx(db_);
        bool ok = db_.exec("CREATE TABLE IF NOT EXISTS facsimiles (id TEXT PRIMARY KEY, name TEXT NOT NULL, png BLOB NOT NULL,"
                           " w_mm REAL NOT NULL, h_mm REAL NOT NULL, use_count INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL,"
                           " last_used_at TEXT)");
        if (!ok || !tx.commit()) return false;
        db_.setUserVersion(3);
    }
    return true;
}

// ---------------------------------------------------------------- facsimiles

std::vector<FacsimileInfo> Library::facsimiles() {
    std::vector<FacsimileInfo> out;
    Stmt q = db_.prep("SELECT id,name,png,w_mm,h_mm,use_count,created_at,last_used_at FROM facsimiles"
                      " ORDER BY COALESCE(last_used_at, created_at) DESC");
    while (q.step()) {
        FacsimileInfo f;
        f.id = q.utf8(0);
        f.name = q.text(1);
        f.png = q.blob(2);
        f.wMm = q.d(3);
        f.hMm = q.d(4);
        f.useCount = (int)q.i(5);
        f.createdAt = q.utf8(6);
        f.lastUsedAt = q.utf8(7);
        out.push_back(std::move(f));
    }
    return out;
}

bool Library::saveFacsimile(FacsimileInfo& f) {
    if (f.png.empty()) return false;
    if (f.id.empty()) {
        f.id = newUuid();
        f.createdAt = nowIsoUtc();
        Stmt q = db_.prep("INSERT INTO facsimiles(id,name,png,w_mm,h_mm,created_at) VALUES(?,?,?,?,?,?)");
        q.bind(1, f.id).bind(2, f.name).bindBlob(3, f.png.data(), f.png.size()).bind(4, f.wMm).bind(5, f.hMm).bind(6, f.createdAt);
        return q.run();
    }
    Stmt q = db_.prep("UPDATE facsimiles SET name=?, png=?, w_mm=?, h_mm=? WHERE id=?");
    q.bind(1, f.name).bindBlob(2, f.png.data(), f.png.size()).bind(3, f.wMm).bind(4, f.hMm).bind(5, f.id);
    return q.run();
}

void Library::renameFacsimile(const std::string& id, const std::wstring& name) {
    db_.prep("UPDATE facsimiles SET name=? WHERE id=?").bind(1, name).bind(2, id).run();
}

void Library::markFacsimileUsed(const std::string& id) {
    db_.prep("UPDATE facsimiles SET use_count=use_count+1, last_used_at=? WHERE id=?").bind(1, nowIsoUtc()).bind(2, id).run();
}

void Library::deleteFacsimile(const std::string& id) { db_.prep("DELETE FROM facsimiles WHERE id=?").bind(1, id).run(); }

// ---------------------------------------------------------------- templates

std::vector<TemplateGroup> Library::templateGroups() {
    std::vector<TemplateGroup> out;
    Stmt q = db_.prep("SELECT g.id, g.name, (SELECT COUNT(*) FROM templates t WHERE t.group_id=g.id) FROM template_groups g ORDER BY g.sort, g.name");
    while (q.step()) out.push_back({q.utf8(0), q.text(1), (int)q.i(2)});
    return out;
}

std::string Library::ensureGroup(const std::wstring& name) {
    std::wstring n = name;
    while (!n.empty() && n.back() == L' ') n.pop_back();
    while (!n.empty() && n.front() == L' ') n.erase(0, 1);
    if (n.empty()) return {};
    Stmt q = db_.prep("SELECT id FROM template_groups WHERE name=?");
    q.bind(1, n);
    if (q.step()) return q.utf8(0);
    std::string id = newUuid();
    Stmt c = db_.prep("SELECT COALESCE(MAX(sort),0)+1 FROM template_groups");
    int sort = c.step() ? (int)c.i(0) : 1;
    db_.prep("INSERT INTO template_groups(id,name,sort) VALUES(?,?,?)").bind(1, id).bind(2, n).bind(3, sort).run();
    return id;
}

std::vector<TemplateTag> Library::templateTags() {
    std::vector<TemplateTag> out;
    Stmt q = db_.prep("SELECT id,name,color FROM tags ORDER BY name");
    while (q.step()) out.push_back({q.utf8(0), q.text(1), (uint32_t)q.i(2)});
    return out;
}

std::string Library::ensureTag(const std::wstring& name) {
    std::wstring n = name;
    while (!n.empty() && n.back() == L' ') n.pop_back();
    while (!n.empty() && n.front() == L' ') n.erase(0, 1);
    if (n.empty()) return {};
    Stmt q = db_.prep("SELECT id FROM tags WHERE name=?");
    q.bind(1, n);
    if (q.step()) return q.utf8(0);
    // colours from the northern palette, in turn
    static const uint32_t palette[] = {0x88C0D0, 0xA3BE8C, 0xEBCB8B, 0xD08770, 0xB48EAD, 0x81A1C1, 0xBF616A, 0x8FBCBB};
    Stmt c = db_.prep("SELECT COUNT(*) FROM tags");
    int k = c.step() ? (int)c.i(0) : 0;
    std::string id = newUuid();
    db_.prep("INSERT INTO tags(id,name,color) VALUES(?,?,?)").bind(1, id).bind(2, n).bind(3, (i64)palette[k % 8]).run();
    return id;
}

std::vector<TemplateInfo> Library::templates() {
    std::vector<TemplateInfo> out;
    Stmt q = db_.prep("SELECT id,COALESCE(group_id,''),name,COALESCE(description,''),favorite,use_count,created_at,updated_at,COALESCE(last_used_at,'')"
                      " FROM templates ORDER BY favorite DESC, name COLLATE NOCASE");
    while (q.step()) {
        TemplateInfo t;
        t.id = q.utf8(0);
        t.groupId = q.utf8(1);
        t.name = q.text(2);
        t.description = q.text(3);
        t.favorite = q.i(4) != 0;
        t.useCount = (int)q.i(5);
        t.createdAt = q.utf8(6);
        t.updatedAt = q.utf8(7);
        t.lastUsedAt = q.utf8(8);
        out.push_back(std::move(t));
    }
    Stmt tq = db_.prep("SELECT template_id, tag_id FROM template_tags");
    while (tq.step()) {
        std::string tid = tq.utf8(0), tag = tq.utf8(1);
        for (auto& t : out) if (t.id == tid) t.tagIds.push_back(tag);
    }
    return out;
}

bool Library::templateNameTaken(const std::wstring& name, const std::string& groupId, const std::string& exceptId) {
    Stmt q = db_.prep("SELECT 1 FROM templates WHERE name=? AND COALESCE(group_id,'')=? AND id<>?");
    q.bind(1, name).bind(2, groupId).bind(3, exceptId);
    return q.step();
}

bool Library::saveTemplate(TemplateInfo& t, const Bytes& snapshot) {
    Tx tx(db_);
    std::string now = nowIsoUtc();
    bool ok;
    if (t.id.empty()) {
        t.id = newUuid();
        t.createdAt = now;
        Stmt q = db_.prep("INSERT INTO templates(id,name,group_id,description,snapshot,favorite,use_count,created_at,updated_at) VALUES(?,?,?,?,?,?,0,?,?)");
        q.bind(1, t.id).bind(2, t.name);
        if (t.groupId.empty()) q.bindNull(3); else q.bind(3, t.groupId);
        q.bind(4, t.description).bindBlob(5, snapshot.data(), snapshot.size()).bind(6, t.favorite ? 1 : 0).bind(7, now).bind(8, now);
        ok = q.run();
    } else {
        Stmt q = db_.prep("UPDATE templates SET name=?, group_id=?, description=?, favorite=?, updated_at=? WHERE id=?");
        q.bind(1, t.name);
        if (t.groupId.empty()) q.bindNull(2); else q.bind(2, t.groupId);
        q.bind(3, t.description).bind(4, t.favorite ? 1 : 0).bind(5, now).bind(6, t.id);
        ok = q.run();
        if (ok && !snapshot.empty()) ok = db_.prep("UPDATE templates SET snapshot=? WHERE id=?").bindBlob(1, snapshot.data(), snapshot.size()).bind(2, t.id).run();
    }
    t.updatedAt = now;
    if (ok) ok = db_.prep("DELETE FROM template_tags WHERE template_id=?").bind(1, t.id).run();
    for (auto& tag : t.tagIds)
        if (ok) ok = db_.prep("INSERT OR IGNORE INTO template_tags(template_id,tag_id) VALUES(?,?)").bind(1, t.id).bind(2, tag).run();
    // groups and tags nobody uses any more disappear
    if (ok) db_.exec("DELETE FROM tags WHERE id NOT IN (SELECT tag_id FROM template_tags)");
    return ok && tx.commit();
}

bool Library::updateTemplateSnapshot(const std::string& id, const Bytes& snapshot) {
    return db_.prep("UPDATE templates SET snapshot=?, updated_at=? WHERE id=?").bindBlob(1, snapshot.data(), snapshot.size()).bind(2, nowIsoUtc()).bind(3, id).run() &&
           db_.changes() > 0;
}

bool Library::templateSnapshot(const std::string& id, Bytes& out) {
    Stmt q = db_.prep("SELECT snapshot FROM templates WHERE id=?");
    q.bind(1, id);
    if (!q.step()) return false;
    out = q.blob(0);
    return !out.empty();
}

void Library::markTemplateUsed(const std::string& id) {
    db_.prep("UPDATE templates SET use_count=use_count+1, last_used_at=? WHERE id=?").bind(1, nowIsoUtc()).bind(2, id).run();
}

void Library::setTemplateFavorite(const std::string& id, bool fav) {
    db_.prep("UPDATE templates SET favorite=? WHERE id=?").bind(1, fav ? 1 : 0).bind(2, id).run();
}

void Library::deleteTemplate(const std::string& id) {
    db_.prep("DELETE FROM templates WHERE id=?").bind(1, id).run();
    db_.exec("DELETE FROM tags WHERE id NOT IN (SELECT tag_id FROM template_tags)");
    db_.exec("DELETE FROM template_groups WHERE id NOT IN (SELECT group_id FROM templates WHERE group_id IS NOT NULL)");
}

std::string Library::kv(const std::string& key, const std::string& def) {
    Stmt q = db_.prep("SELECT value FROM settings WHERE key=?");
    q.bind(1, key);
    return q.step() ? q.utf8(0) : def;
}

void Library::setKv(const std::string& key, const std::string& value) {
    db_.prep("INSERT INTO settings(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value")
        .bind(1, key).bind(2, value).run();
}

int Library::kvInt(const std::string& key, int def) {
    std::string s = kv(key);
    if (s.empty()) return def;
    return atoi(s.c_str());
}

void Library::setKvInt(const std::string& key, int value) { setKv(key, std::to_string(value)); }

void Library::addRecent(const std::wstring& path) {
    db_.prep("INSERT INTO recent_files(path,format,opened_at) VALUES(?,?,?) ON CONFLICT(path) DO UPDATE SET"
             " opened_at=excluded.opened_at, format=excluded.format")
        .bind(1, path).bind(2, formatOfPath(path)).bind(3, nowIsoUtc()).run();
    db_.exec("DELETE FROM recent_files WHERE pinned=0 AND path NOT IN (SELECT path FROM recent_files ORDER BY opened_at DESC LIMIT 50)");
}

std::vector<RecentFile> Library::recent(int limit) {
    std::vector<RecentFile> out;
    Stmt q = db_.prep("SELECT path,format,opened_at,pinned FROM recent_files ORDER BY pinned DESC, opened_at DESC LIMIT ?");
    q.bind(1, limit);
    while (q.step()) out.push_back({q.text(0), q.utf8(1), q.utf8(2), q.i(3) != 0});
    return out;
}

void Library::removeRecent(const std::wstring& path) { db_.prep("DELETE FROM recent_files WHERE path=?").bind(1, path).run(); }
void Library::clearRecent() { db_.exec("DELETE FROM recent_files WHERE pinned=0"); }

}  // namespace sc
