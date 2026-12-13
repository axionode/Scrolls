#pragma once
// Session and crash recovery (ADR-0017): session.db snapshots written by a background thread,
// plus a memory-mapped hot journal per document that survives a crash or a killed process.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "doc/edit.h"
#include "storage/sqlite.h"

namespace sc {

struct SessionDoc {
    std::string id;
    std::wstring title, path;
    std::string format, encoding;
    bool dirtyFile = false;
    bool open = true;            // was open when the last session ended
    std::string updatedAt;
    std::string view;            // caret and scroll (JSON)
    bool isTemplate = false;
    std::string templateId;
};

class HotJournal {
public:
    ~HotJournal() { close(); }
    bool open(const std::wstring& path, const std::string& docId);
    void close();
    bool append(uint64_t seq, const std::string& payload);   // false when full
    void reset(uint64_t baseSeq);                            // drop everything up to baseSeq
    std::vector<std::pair<uint64_t, std::string>> read() const;
    uint64_t base() const;

private:
    void* file_ = nullptr;
    void* map_ = nullptr;
    unsigned char* view_ = nullptr;
    size_t size_ = 0;
};

class Session {
public:
    ~Session() { stop(); }
    bool open(const std::wstring& dataDir);
    void stop();
    bool lastShutdownClean() const { return cleanBefore_; }
    void markCleanShutdown();

    std::vector<SessionDoc> list(bool openOnly);
    bool load(const std::string& id, doc::Document& d, SessionDoc& info, int* replayed = nullptr);
    void forget(const std::string& id);                          // remove completely
    void setOpenFlag(const std::string& id, bool open);
    void purgeClosed(int days);

    // per change: write the forward ops to the hot journal right away (microseconds)
    void journal(const std::string& id, const std::vector<doc::Op>& ops);
    // snapshot: serialised on the caller's thread, written by the writer thread
    void snapshot(const std::string& id, const doc::Document& d, const SessionDoc& info);
    void flush();                                                // waits until the writer is idle
    // pictures live in their own table: written once when they first appear, not with every snapshot
    void saveMedia(const std::string& id, const doc::Document& d);
    void replaceMedia(const std::string& id, uint64_t mediaId, const doc::Media& m);   // always written (spreadsheet blobs)
    uint64_t seqOf(const std::string& id);

private:
    struct Job {
        std::string id;
        std::string blob;      // compressed document JSON
        SessionDoc info;
        uint64_t seq = 0;
    };
    void writerLoop();
    HotJournal& journalFor(const std::string& id);
    void write(Job& j, Db& wdb);

    Db db_;                    // UI thread reads
    std::wstring dir_;
    bool cleanBefore_ = true;
    std::map<std::string, HotJournal> journals_;
    std::map<std::string, uint64_t> seq_;
    std::mutex mu_;
    std::condition_variable cv_, idle_;
    std::deque<Job> jobs_;
    bool busy_ = false, stop_ = false;
    std::thread writer_;
    std::map<std::string, uint64_t> committedSeq_;   // guarded by mu_
    std::map<std::string, std::set<uint64_t>> mediaSaved_;   // UI thread
};

std::string newUuid();

}  // namespace sc
