// .scroll: native lossless format (SCHEMA.md): ZIP with mimetype, document.json, meta.json.
#include "doc/serialize.h"
#include "formats/formats.h"

namespace sc::fmt {

ImportResult importScroll(const Bytes& data) {
    ImportResult r;
    std::string mime, js;
    if (!zipRead(data, "mimetype", mime) || mime.rfind("application/x-scrolls", 0) != 0 || !zipRead(data, "document.json", js)) {
        r.error = "corrupt";
        return r;
    }
    if (!doc::documentFromJson(js, r.doc)) { r.error = "corrupt"; return r; }
    for (auto& [k, v] : r.doc.meta.fields) r.sourceProps[k] = v;
    r.ok = true;
    return r;
}

Bytes exportScroll(const doc::Document& d) {
    std::vector<ZipEntry> e;
    e.push_back({"mimetype", "application/x-scrolls", true});
    e.push_back({"document.json", doc::documentToJson(d), false});
    e.push_back({"meta.json", json::write(doc::metaToJson(d.meta)), false});
    return zipWrite(e);
}

}  // namespace sc::fmt
