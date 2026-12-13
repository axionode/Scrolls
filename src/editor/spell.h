#pragma once
// Spell checking RU / EN / CS with Hunspell (ADR-0015). The dictionaries ship inside the exe, are unpacked once into
// Scrolls Data\dict and load on a background thread; until they are ready nothing is underlined.
#include <atomic>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "doc/model.h"

struct Hunhandle;

namespace sc::editor {

struct SpellRange { int a = 0, e = 0; };

class Speller {
public:
    enum Lang { Ru = 0, En = 1, Cs = 2, LangCount };
    ~Speller();
    // userWords: the personal dictionary, one word per line
    void start(const std::wstring& dataDir, const std::string& userWords);
    bool ready() const { return ready_.load(); }
    uint64_t rev() const { return rev_.load(); }

    bool enabled = true;
    bool langOn[LangCount] = {true, true, true};
    void setLang(Lang l, bool on);

    bool correct(const Text& word);
    std::vector<Text> suggest(const Text& word, int max = 6);
    void addWord(const Text& word);       // personal dictionary for this run; the caller persists it
    void ignore(const Text& word);        // until the app closes
    std::string userWordsText() const;

    // misspelled words of a paragraph, cached by block id and version
    const std::vector<SpellRange>& check(const doc::Block& b);

private:
    void load(std::wstring dir);
    bool checkWord(const Text& w);
    struct Cached { uint32_t version = 0; uint64_t rev = 0; std::vector<SpellRange> ranges; };
    Hunhandle* h_[LangCount] = {};
    std::thread loader_;
    std::atomic<bool> ready_{false};
    std::atomic<uint64_t> rev_{1};
    std::vector<std::string> pendingUser_;
    std::unordered_set<std::u16string> user_, ignored_;
    std::unordered_map<uint64_t, Cached> cache_;
    std::unordered_map<std::u16string, bool> words_;   // memo of checked words
};

Speller& speller();

// Word boundaries for spelling: letters with inner apostrophes and hyphens. False when pos is not inside a word.
bool spellWordAt(const Text& t, int pos, int& s, int& e);

}  // namespace sc::editor
