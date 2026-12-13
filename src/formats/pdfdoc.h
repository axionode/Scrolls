#pragma once
// PDF mode (ADR-0024): read an existing PDF, put facsimiles on its pages, rewrite its metadata, save.
// Portable: own object parser (xref tables and streams, object streams, update chains), own writer.
// The text of the PDF is never edited; pages are shown by Windows (Windows.Data.Pdf) on the app side.
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/base.h"
#include "doc/model.h"

namespace sc::pdf {

struct Obj;
using Dict = std::vector<std::pair<std::string, Obj>>;

struct Obj {
    enum T : uint8_t { Null, Bool, Int, Real, Str, Name, Arr, Dic, Ref, Stream };
    T t = Null;
    bool b = false;
    int64_t i = 0;
    double r = 0;
    std::string s;               // string bytes or name (without the slash)
    bool hex = false;
    std::vector<Obj> a;
    Dict d;
    uint32_t num = 0, gen = 0;   // Ref
    std::string data;            // Stream: raw (still encoded) bytes
    const Obj* get(const std::string& k) const;
    Obj* get(const std::string& k);
    void set(const std::string& k, Obj v);
    void erase(const std::string& k);
    double number() const { return t == Int ? (double)i : t == Real ? r : 0; }
    bool isDict() const { return t == Dic || t == Stream; }
    static Obj integer(int64_t v) { Obj o; o.t = Int; o.i = v; return o; }
    static Obj real(double v) { Obj o; o.t = Real; o.r = v; return o; }
    static Obj name(const std::string& n) { Obj o; o.t = Name; o.s = n; return o; }
    static Obj str(const std::string& v, bool hex = true) { Obj o; o.t = Str; o.s = v; o.hex = hex; return o; }
    static Obj ref(uint32_t n, uint32_t g = 0) { Obj o; o.t = Ref; o.num = n; o.gen = g; return o; }
    static Obj dict() { Obj o; o.t = Dic; return o; }
    static Obj array() { Obj o; o.t = Arr; return o; }
};

struct PageInfo {
    uint32_t num = 0, gen = 0;   // object of the page dictionary
    double box[4] = {0, 0, 612, 792};   // visible area (CropBox, else MediaBox), points
    int rotate = 0;              // 0, 90, 180, 270 clockwise
    Obj resources;               // inherited resources (fonts, images), resolved one level
    double viewW() const { return (rotate % 180) ? box[3] - box[1] : box[2] - box[0]; }   // points, as shown
    double viewH() const { return (rotate % 180) ? box[2] - box[0] : box[3] - box[1]; }
};

// A picture to put on a page: rectangle in the page as shown (points from the top-left corner).
struct Stamp {
    int page = 0;                // 0-based
    double x = 0, y = 0, w = 0, h = 0;
    uint64_t media = 0;
};

class Document {
public:
    // error: "encrypted", "corrupt"
    bool load(const Bytes& data, std::string& error);
    const std::vector<PageInfo>& pages() const { return pages_; }
    bool isSigned() const { return signed_; }
    int updates() const { return updates_; }           // incremental updates after the original
    // every property found: Info keys (decoded), "xmp" when an XMP packet is there, producer etc.
    const std::map<std::string, std::string>& info() const { return info_; }
    std::vector<std::string> traces() const;
    // For reading page contents (pdftext.cpp): an object behind a reference, the page dictionary, decoded stream data.
    // imageFilter (optional): the image codec left encoded (DCTDecode, JPXDecode...), empty when fully decoded.
    Obj get(const Obj& o) { return resolve(o); }
    Obj page(int index) { return index >= 0 && index < (int)pages_.size() ? object(pages_[(size_t)index].num) : Obj{}; }
    bool streamData(const Obj& s, std::string& out, std::string* imageFilter = nullptr);
    // Clean rebuild (default) or an appended update (keeps a signature verifiable for the original revision).
    // meta: only filled fields are written; pictures come from media (PNG or JPEG).
    Bytes save(const std::vector<Stamp>& stamps, const doc::Meta& meta, const std::map<uint64_t, doc::Media>& media, bool incremental);

private:
    struct XEntry { uint8_t type = 0; uint64_t off = 0; uint32_t gen = 0; uint32_t stm = 0, idx = 0; };
    const Bytes* data_ = nullptr;
    Bytes bytes_;
    std::map<uint32_t, XEntry> xref_;
    std::map<uint32_t, Obj> cache_;
    Obj trailer_;
    std::vector<PageInfo> pages_;
    std::map<std::string, std::string> info_;
    bool signed_ = false, xrefStream_ = false;
    int updates_ = 0;
    uint64_t lastXref_ = 0;
    std::string idFirst_;
    std::string str_;            // the file as a string for the parser (one copy, not one per object)

    bool readXref(uint64_t off, int depth);
    bool scanObjects();
    const Obj& object(uint32_t num);
    Obj resolve(const Obj& o);
    void collectPages(const Obj& node, Obj resources, const Obj* media, const Obj* crop, int rotate, int depth);
    void readInfo();
};

std::string decodeText(const std::string& pdfString);    // PDFDocEncoding or UTF-16BE -> UTF-8
std::string isoDate(const std::string& pdfDate);         // D:20240301093000+01'00' -> 2024-03-01T08:30:00Z
bool inflate(const std::string& in, std::string& out);

}  // namespace sc::pdf
