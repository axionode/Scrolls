// M0 tests: inherited core plus smoke tests of every vendored library (ADR-0001, ADR-0022).
#include <cstring>
#include <string>

#include "runner.h"

#include "core/i18n.h"
#include "core/json.h"
#include "core/text.h"

#include "hunspell.h"
#include "md4c.h"
#include "miniz.h"
#include "pugixml.hpp"

using namespace sc;

TEST(text_utf8_roundtrip) {
    std::wstring w = L"Договор аренды № 12 – «Прага» · Zürich";
    CHECK(fromUtf8(toUtf8(w)) == w);
    CHECK(toUtf8(L"м²") == "\xD0\xBC\xC2\xB2");
    CHECK(trim(L"  \tтекст \t") == L"текст");
    CHECK(lower(L"ДОКУМЕНТ Scrolls") == L"документ scrolls");
}

TEST(json_roundtrip) {
    json::Value v = json::Value::obj();
    v.set("title", json::Value::str("Договор"));
    v.set("pages", json::Value::num(12));
    v.set("ok", json::Value::boolean(true));
    json::Value back;
    CHECK(json::parse(json::write(v), back));
    CHECK(back.getStr("title") == "Договор");
    CHECK(back.getNum("pages") == 12);
    CHECK(back.getBool("ok"));
    json::Value bad;
    CHECK(!json::parse("{\"a\":", bad));
}

TEST(i18n_both_languages) {
    for (int i = 0; i < (int)S::Count; ++i) {
        CHECK(std::wcslen(trIn((S)i, Lang::En)) > 0);
        CHECK(std::wcslen(trIn((S)i, Lang::Ru)) > 0);
    }
    CHECK(std::wstring(trIn(S::CmdCleanText, Lang::Ru)) == L"Очистка до текста");
}

TEST(miniz_zip_roundtrip) {
    // DOCX, ODT and .scroll are ZIP containers (ADR-0009)
    mz_zip_archive zw;
    std::memset(&zw, 0, sizeof(zw));
    CHECK(mz_zip_writer_init_heap(&zw, 0, 0));
    const char* mime = "application/x-scrolls";
    CHECK(mz_zip_writer_add_mem(&zw, "mimetype", mime, std::strlen(mime), MZ_NO_COMPRESSION));
    std::string body(5000, 'a');
    CHECK(mz_zip_writer_add_mem(&zw, "document.json", body.data(), body.size(), MZ_BEST_COMPRESSION));
    void* buf = nullptr;
    size_t size = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&zw, &buf, &size));
    mz_zip_writer_end(&zw);
    CHECK(size > 0 && size < 1000);  // 5000 identical bytes compress well

    mz_zip_archive zr;
    std::memset(&zr, 0, sizeof(zr));
    CHECK(mz_zip_reader_init_mem(&zr, buf, size, 0));
    CHECK(mz_zip_reader_get_num_files(&zr) == 2);
    size_t outSize = 0;
    void* out = mz_zip_reader_extract_file_to_heap(&zr, "document.json", &outSize, 0);
    CHECK(out && outSize == body.size() && std::memcmp(out, body.data(), outSize) == 0);
    mz_free(out);
    mz_zip_reader_end(&zr);
    mz_free(buf);
}

TEST(pugixml_docx_like) {
    const char* xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>"
        "<w:p><w:r><w:rPr><w:b/></w:rPr><w:t xml:space=\"preserve\">Договор </w:t></w:r><w:r><w:t>аренды</w:t></w:r></w:p>"
        "</w:body></w:document>";
    pugi::xml_document doc;
    CHECK(doc.load_string(xml));
    std::string text;
    int bold = 0;
    for (pugi::xml_node r : doc.child("w:document").child("w:body").child("w:p").children("w:r")) {
        if (r.child("w:rPr").child("w:b")) ++bold;
        text += r.child("w:t").text().get();
    }
    CHECK(text == "Договор аренды");
    CHECK(bold == 1);
    pugi::xml_document broken;
    CHECK(!broken.load_string("<a><b></a>"));
}

namespace {
struct MdCount { int headings = 0, items = 0, strong = 0; };
}

TEST(md4c_parse) {
    const std::string md = "# Заголовок\n\nТекст **жирный**.\n\n- один\n- два\n";
    MdCount cnt;
    MD_PARSER p;
    std::memset(&p, 0, sizeof(p));
    p.flags = MD_DIALECT_GITHUB;
    p.enter_block = [](MD_BLOCKTYPE t, void*, void* u) -> int {
        auto* c = static_cast<MdCount*>(u);
        if (t == MD_BLOCK_H) ++c->headings;
        if (t == MD_BLOCK_LI) ++c->items;
        return 0;
    };
    p.leave_block = [](MD_BLOCKTYPE, void*, void*) -> int { return 0; };
    p.enter_span = [](MD_SPANTYPE t, void*, void* u) -> int {
        if (t == MD_SPAN_STRONG) ++static_cast<MdCount*>(u)->strong;
        return 0;
    };
    p.leave_span = [](MD_SPANTYPE, void*, void*) -> int { return 0; };
    p.text = [](MD_TEXTTYPE, const MD_CHAR*, MD_SIZE, void*) -> int { return 0; };
    CHECK(md_parse(md.data(), (MD_SIZE)md.size(), &p, &cnt) == 0);
    CHECK(cnt.headings == 1);
    CHECK(cnt.items == 2);
    CHECK(cnt.strong == 1);
}

TEST(hunspell_ru_en) {
    std::string d = std::string(SC_SOURCE_DIR) + "/assets/dict/";
    Hunhandle* ru = Hunspell_create((d + "ru_RU.aff").c_str(), (d + "ru_RU.dic").c_str());
    Hunhandle* en = Hunspell_create((d + "en_US.aff").c_str(), (d + "en_US.dic").c_str());
    CHECK(ru != nullptr);
    CHECK(en != nullptr);
    if (ru) {
        CHECK(Hunspell_spell(ru, "договор") != 0);
        CHECK(Hunspell_spell(ru, "аренды") != 0);
        CHECK(Hunspell_spell(ru, "дагавор") == 0);
        // mixed alphabet: Latin "o" inside a Cyrillic word must be an error (ADR-0015)
        CHECK(Hunspell_spell(ru, "Мoсква") == 0);
        Hunspell_destroy(ru);
    }
    if (en) {
        CHECK(Hunspell_spell(en, "agreement") != 0);
        CHECK(Hunspell_spell(en, "agreemnt") == 0);
        Hunspell_destroy(en);
    }
}
