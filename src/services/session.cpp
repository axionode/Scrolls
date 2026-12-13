#include "services/session.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstring>

#include "doc/serialize.h"
#include "miniz.h"

namespace sc {

namespace {
constexpr size_t kJournalSize = 8u << 20;
constexpr uint32_t kMagic = 0x4A484353;   // "SCHJ"

std::string compress(const std::string& s) {
    mz_ulong bound = mz_compressBound((mz_ulong)s.size());
    std::string out(4 + bound, '\0');
    uint32_t n = (uint32_t)s.size();
    memcpy(out.data(), &n, 4);
    if (mz_compress2(reinterpret_cast<unsigned char*>(out.data() + 4), &bound, reinterpret_cast<const unsigned char*>(s.data()),
                     (mz_ulong)s.size(), 3) != MZ_OK)
        return {};
    out.resize(4 + bound);
    return out;
}

bool decompress(const std::string& in, std::string& out) {
    if (in.size() < 4) return false;
    uint32_t n = 0;
    memcpy(&n, in.data(), 4);
    out.assign(n, '\0');
    mz_ulong got = n;
    return mz_uncompress(reinterpret_cast<unsigned char*>(out.data()), &got, reinterpret_cast<const unsigned char*>(in.data() + 4),
                         (mz_ulong)(in.size() - 4)) == MZ_OK && got == n;
}

std::string nowIso() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

const char* kSchema =
    "CREATE TABLE IF NOT EXISTS documents (id TEXT PRIMARY KEY, title TEXT, path TEXT, format TEXT, encoding TEXT,"
    " dirty INTEGER NOT NULL DEFAULT 0, open INTEGER NOT NULL DEFAULT 1, data BLOB, seq INTEGER NOT NULL DEFAULT 0,"
    " view TEXT, is_template INTEGER NOT NULL DEFAULT 0, template_id TEXT, updated_at TEXT, closed_at TEXT);"
    "CREATE TABLE IF NOT EXISTS session_state (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
    "CREATE TABLE IF NOT EXISTS media (doc_id TEXT NOT NULL, media_id INTEGER NOT NULL, mime TEXT, w INTEGER, h INTEGER,"
    " data BLOB, PRIMARY KEY(doc_id, media_id));";
}  // namespace

std::string newUuid() {
    GUID g;
    CoCreateGuid(&g);
    char buf[40];
    snprintf(buf, sizeof(buf), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", (unsigned long)g.Data1, g.Data2, g.Data3,
             g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

// ---------------------------------------------------------------- hot journal

bool HotJournal::open(const std::wstring& path, const std::string& docId) {
    close();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool fresh = GetLastError() != ERROR_ALREADY_EXISTS;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    if ((size_t)sz.QuadPart < kJournalSize) fresh = true;
    HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, (DWORD)kJournalSize, nullptr);
    if (!m) { CloseHandle(f); return false; }
    void* v = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, kJournalSize);
    if (!v) { CloseHandle(m); CloseHandle(f); return false; }
    file_ = f;
    map_ = m;
    view_ = static_cast<unsigned char*>(v);
    size_ = kJournalSize;
    uint32_t magic = 0;
    memcpy(&magic, view_, 4);
    if (fresh || magic != kMagic || memcmp(view_ + 8, docId.c_str(), std::min<size_t>(docId.size(), 36)) != 0) {
        memset(view_, 0, 64);
        memcpy(view_, &kMagic, 4);
        uint32_t ver = 1;
        memcpy(view_ + 4, &ver, 4);
        memcpy(view_ + 8, docId.c_str(), std::min<size_t>(docId.size(), 36));
        uint32_t off = 64;
        memcpy(view_ + 56, &off, 4);
    }
    return true;
}

void HotJournal::close() {
    if (view_) { FlushViewOfFile(view_, 0); UnmapViewOfFile(view_); }
    if (map_) CloseHandle((HANDLE)map_);
    if (file_) CloseHandle((HANDLE)file_);
    view_ = nullptr;
    map_ = file_ = nullptr;
}

uint64_t HotJournal::base() const {
    uint64_t b = 0;
    if (view_) memcpy(&b, view_ + 48, 8);
    return b;
}

bool HotJournal::append(uint64_t seq, const std::string& payload) {
    if (!view_) return false;
    uint32_t off = 0;
    memcpy(&off, view_ + 56, 4);
    size_t need = 16 + payload.size();
    size_t padded = (need + 7) & ~(size_t)7;
    if (off + padded > size_) return false;
    uint32_t len = (uint32_t)payload.size();
    memcpy(view_ + off, &seq, 8);
    memcpy(view_ + off + 8, &len, 4);
    memcpy(view_ + off + 16, payload.data(), payload.size());
    mz_ulong crc = mz_crc32(MZ_CRC32_INIT, view_ + off, 12);
    crc = mz_crc32(crc, view_ + off + 16, payload.size());
    uint32_t c = (uint32_t)crc;
    memcpy(view_ + off + 12, &c, 4);
    uint32_t next = (uint32_t)(off + padded);
    memcpy(view_ + 56, &next, 4);   // last: a torn write leaves the entry invisible
    return true;
}

std::vector<std::pair<uint64_t, std::string>> HotJournal::read() const {
    std::vector<std::pair<uint64_t, std::string>> out;
    if (!view_) return out;
    uint32_t end = 0;
    memcpy(&end, view_ + 56, 4);
    end = std::min<uint32_t>(end, (uint32_t)size_);
    uint64_t b = base(), last = b;
    for (uint32_t off = 64; off + 16 <= end;) {
        uint64_t seq;
        uint32_t len, crc;
        memcpy(&seq, view_ + off, 8);
        memcpy(&len, view_ + off + 8, 4);
        memcpy(&crc, view_ + off + 12, 4);
        if (off + 16 + (size_t)len > end) break;
        mz_ulong c = mz_crc32(MZ_CRC32_INIT, view_ + off, 12);
        c = mz_crc32(c, view_ + off + 16, len);
        if ((uint32_t)c != crc) break;
        if (seq > last) {
            out.emplace_back(seq, std::string(reinterpret_cast<const char*>(view_ + off + 16), len));
            last = seq;
        }
        off += (uint32_t)((16 + (size_t)len + 7) & ~(size_t)7);
    }
    return out;
}

void HotJournal::reset(uint64_t baseSeq) {
    if (!view_) return;
    auto keep = read();
    memcpy(view_ + 48, &baseSeq, 8);
    uint32_t off = 64;
    memcpy(view_ + 56, &off, 4);
    for (auto& [s, p] : keep)
        if (s > baseSeq) append(s, p);
}

// ---------------------------------------------------------------- session

bool Session::open(const std::wstring& dataDir) {
    dir_ = dataDir;
    CreateDirectoryW((dir_ + L"\\recovery").c_str(), nullptr);
    if (!db_.open(dir_ + L"\\session.db", nullptr, true)) return false;
    db_.exec(kSchema);
    Stmt q = db_.prep("SELECT value FROM session_state WHERE key='clean'");
    cleanBefore_ = !q.step() || q.utf8(0) == "1";
    db_.exec("INSERT INTO session_state(key,value) VALUES('clean','0') ON CONFLICT(key) DO UPDATE SET value='0'");
    writer_ = std::thread([this] { writerLoop(); });
    return true;
}

void Session::stop() {
    if (writer_.joinable()) {
        {
            std::lock_guard<std::mutex> l(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        writer_.join();
    }
    journals_.clear();
    db_.close();
}

void Session::markCleanShutdown() {
    flush();
    db_.exec("INSERT INTO session_state(key,value) VALUES('clean','1') ON CONFLICT(key) DO UPDATE SET value='1'");
}

std::vector<SessionDoc> Session::list(bool openOnly) {
    std::vector<SessionDoc> out;
    Stmt q = db_.prep(openOnly ? "SELECT id,title,path,format,encoding,dirty,open,updated_at,view,is_template,template_id FROM documents WHERE open=1 ORDER BY updated_at DESC"
                               : "SELECT id,title,path,format,encoding,dirty,open,updated_at,view,is_template,template_id FROM documents ORDER BY updated_at DESC");
    while (q.step()) {
        SessionDoc s;
        s.id = q.utf8(0);
        s.title = q.text(1);
        s.path = q.text(2);
        s.format = q.utf8(3);
        s.encoding = q.utf8(4);
        s.dirtyFile = q.i(5) != 0;
        s.open = q.i(6) != 0;
        s.updatedAt = q.utf8(7);
        s.view = q.utf8(8);
        s.isTemplate = q.i(9) != 0;
        s.templateId = q.utf8(10);
        out.push_back(s);
    }
    return out;
}

HotJournal& Session::journalFor(const std::string& id) {
    auto it = journals_.find(id);
    if (it != journals_.end()) return it->second;
    HotJournal& j = journals_[id];
    std::wstring path = dir_ + L"\\recovery\\" + std::wstring(id.begin(), id.end()) + L".hot";
    j.open(path, id);
    return j;
}

bool Session::load(const std::string& id, doc::Document& d, SessionDoc& info, int* replayed) {
    flush();
    Stmt q = db_.prep("SELECT title,path,format,encoding,dirty,open,data,seq,view,is_template,template_id,updated_at FROM documents WHERE id=?");
    q.bind(1, id);
    if (!q.step()) return false;
    info.id = id;
    info.title = q.text(0);
    info.path = q.text(1);
    info.format = q.utf8(2);
    info.encoding = q.utf8(3);
    info.dirtyFile = q.i(4) != 0;
    info.open = q.i(5) != 0;
    Bytes blob = q.blob(6);
    uint64_t seq = (uint64_t)q.i(7);
    info.view = q.utf8(8);
    info.isTemplate = q.i(9) != 0;
    info.templateId = q.utf8(10);
    info.updatedAt = q.utf8(11);
    std::string js;
    if (!decompress(std::string(blob.begin(), blob.end()), js) || !doc::documentFromJson(js, d)) return false;
    {
        auto& saved = mediaSaved_[id];
        Stmt mq = db_.prep("SELECT media_id,mime,w,h,data FROM media WHERE doc_id=?");
        mq.bind(1, id);
        while (mq.step()) {
            doc::Media m;
            uint64_t mid = (uint64_t)mq.i(0);
            m.mime = mq.utf8(1);
            m.pxW = (int32_t)mq.i(2);
            m.pxH = (int32_t)mq.i(3);
            m.data = mq.blob(4);
            if (m.data.empty()) continue;
            d.nextId = std::max(d.nextId, mid + 1);
            d.media[mid] = std::move(m);
            saved.insert(mid);
        }
    }
    int n = 0;
    HotJournal& j = journalFor(id);
    uint64_t last = seq;
    for (auto& [s, payload] : j.read()) {
        if (s <= seq) continue;
        std::vector<doc::Op> ops;
        if (!doc::opsFromJson(payload, ops)) break;
        bool ok = true;
        for (auto& op : ops) {
            if (op.kind == doc::Op::Replace && (op.index < 0 || op.index + (int)op.removed.size() > (int)d.blocks.size())) { ok = false; break; }
            doc::applyOp(d, op);
        }
        if (!ok) break;
        last = s;
        ++n;
    }
    for (auto& b : d.blocks) b.version = ++d.verSeq;
    d.ensureNotEmpty();
    seq_[id] = last;
    if (n) info.dirtyFile = true;
    if (replayed) *replayed = n;
    return true;
}

void Session::journal(const std::string& id, const std::vector<doc::Op>& ops) {
    HotJournal& j = journalFor(id);
    uint64_t committed = 0;
    {
        std::lock_guard<std::mutex> l(mu_);
        auto it = committedSeq_.find(id);
        if (it != committedSeq_.end()) committed = it->second;
    }
    if (committed > j.base()) j.reset(committed);
    uint64_t s = ++seq_[id];
    if (!j.append(s, doc::opsToJson(ops))) {
        // journal full: the next snapshot must land first (rare: megabytes of edits without a pause)
        flush();
        std::lock_guard<std::mutex> l(mu_);
        j.reset(committedSeq_[id]);
        j.append(s, doc::opsToJson(ops));
    }
}

uint64_t Session::seqOf(const std::string& id) {
    auto it = seq_.find(id);
    return it == seq_.end() ? 0 : it->second;
}

void Session::replaceMedia(const std::string& id, uint64_t mid, const doc::Media& m) {
    flush();
    Stmt q = db_.prep("INSERT OR REPLACE INTO media(doc_id,media_id,mime,w,h,data) VALUES(?,?,?,?,?,?)");
    q.bind(1, id).bind(2, (i64)mid).bind(3, m.mime).bind(4, (i64)m.pxW).bind(5, (i64)m.pxH).bindBlob(6, m.data.data(), m.data.size());
    if (q.run()) mediaSaved_[id].insert(mid);
}

void Session::saveMedia(const std::string& id, const doc::Document& d) {
    auto& saved = mediaSaved_[id];
    if (saved.size() >= d.media.size()) {
        bool all = true;
        for (auto& [mid, m] : d.media) if (!saved.count(mid)) { all = false; break; }
        if (all) return;
    }
    for (auto& [mid, m] : d.media) {
        if (saved.count(mid)) continue;
        Stmt q = db_.prep("INSERT OR REPLACE INTO media(doc_id,media_id,mime,w,h,data) VALUES(?,?,?,?,?,?)");
        q.bind(1, id).bind(2, (i64)mid).bind(3, m.mime).bind(4, (i64)m.pxW).bind(5, (i64)m.pxH).bindBlob(6, m.data.data(), m.data.size());
        if (q.run()) saved.insert(mid);
    }
}

void Session::snapshot(const std::string& id, const doc::Document& d, const SessionDoc& info) {
    saveMedia(id, d);
    Job job;
    job.id = id;
    job.blob = compress(doc::documentToJson(d, false));
    job.info = info;
    job.seq = seqOf(id);
    {
        std::lock_guard<std::mutex> l(mu_);
        // a newer snapshot of the same document replaces a queued one
        for (auto& q : jobs_) if (q.id == id) { q = std::move(job); cv_.notify_all(); return; }
        jobs_.push_back(std::move(job));
    }
    cv_.notify_all();
}

void Session::flush() {
    std::unique_lock<std::mutex> l(mu_);
    idle_.wait(l, [this] { return jobs_.empty() && !busy_; });
}

void Session::setOpenFlag(const std::string& id, bool open) {
    flush();
    if (open) db_.prep("UPDATE documents SET open=1, closed_at=NULL WHERE id=?").bind(1, id).run();
    else db_.prep("UPDATE documents SET open=0, closed_at=? WHERE id=?").bind(1, nowIso()).bind(2, id).run();
}

void Session::forget(const std::string& id) {
    flush();
    db_.prep("DELETE FROM documents WHERE id=?").bind(1, id).run();
    db_.prep("DELETE FROM media WHERE doc_id=?").bind(1, id).run();
    mediaSaved_.erase(id);
    auto it = journals_.find(id);
    if (it != journals_.end()) { it->second.close(); journals_.erase(it); }
    std::wstring path = dir_ + L"\\recovery\\" + std::wstring(id.begin(), id.end()) + L".hot";
    DeleteFileW(path.c_str());
}

void Session::purgeClosed(int days) {
    // ISO strings compare chronologically
    SYSTEMTIME st;
    GetSystemTime(&st);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    ULARGE_INTEGER u{{ft.dwLowDateTime, ft.dwHighDateTime}};
    u.QuadPart -= (ULONGLONG)days * 24ULL * 3600ULL * 10000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::vector<std::string> ids;
    Stmt q = db_.prep("SELECT id FROM documents WHERE open=0 AND closed_at IS NOT NULL AND closed_at < ?");
    q.bind(1, std::string(buf));
    while (q.step()) ids.push_back(q.utf8(0));
    for (auto& id : ids) forget(id);
}

void Session::write(Job& j, Db& wdb) {
    // runs on the writer thread with its own connection
    Stmt q = wdb.prep(
        "INSERT INTO documents(id,title,path,format,encoding,dirty,open,data,seq,view,is_template,template_id,updated_at)"
        " VALUES(?,?,?,?,?,?,1,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET title=excluded.title, path=excluded.path,"
        " format=excluded.format, encoding=excluded.encoding, dirty=excluded.dirty, data=excluded.data, seq=excluded.seq,"
        " view=excluded.view, is_template=excluded.is_template, template_id=excluded.template_id, updated_at=excluded.updated_at");
    q.bind(1, j.id).bind(2, j.info.title).bind(3, j.info.path).bind(4, j.info.format).bind(5, j.info.encoding)
        .bind(6, j.info.dirtyFile ? 1 : 0).bindBlob(7, j.blob.data(), j.blob.size()).bind(8, (i64)j.seq).bind(9, j.info.view)
        .bind(10, j.info.isTemplate ? 1 : 0).bind(11, j.info.templateId).bind(12, nowIso());
    q.run();
}

void Session::writerLoop() {
    Db wdb;
    wdb.open(dir_ + L"\\session.db", nullptr, true);
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
            if (jobs_.empty()) { if (stop_) break; continue; }
            job = std::move(jobs_.front());
            jobs_.pop_front();
            busy_ = true;
        }
        write(job, wdb);
        {
            std::lock_guard<std::mutex> l(mu_);
            committedSeq_[job.id] = std::max(committedSeq_[job.id], job.seq);
            busy_ = false;
        }
        idle_.notify_all();
    }
    idle_.notify_all();
}

}  // namespace sc
