#pragma once
// JSON form of the model: .scroll document.json, session snapshots, recovery journal, clipboard fragment (SCHEMA.md).
#include <string>
#include <vector>

#include "core/json.h"
#include "doc/edit.h"

namespace sc::doc {

json::Value blockToJson(const Block& b);
bool blockFromJson(const json::Value& v, Block& b);
json::Value metaToJson(const Meta& m);
void metaFromJson(const json::Value& v, Meta& m);
json::Value sectionToJson(const SectionProps& s);
void sectionFromJson(const json::Value& v, SectionProps& s);

std::string documentToJson(const Document& d, bool withMedia = true);   // sessions keep pictures in their own table
bool documentFromJson(const std::string& text, Document& d);

std::string blocksToJson(const std::vector<Block>& blocks, const std::map<uint64_t, Media>* media = nullptr);   // clipboard fragment
bool blocksFromJson(const std::string& text, std::vector<Block>& out, std::map<uint64_t, Media>* media = nullptr);
json::Value floatToJson(const Float& f);
bool floatFromJson(const json::Value& v, Float& f);

std::string opsToJson(const std::vector<Op>& ops);                    // recovery journal record
bool opsFromJson(const std::string& text, std::vector<Op>& out);

}  // namespace sc::doc
