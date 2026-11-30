// Minimal JSON reader for the game's comment-bearing tables (// and /* */ comments allowed).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bres.h"

namespace hw {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    static Json Parse(const std::string& text);  // throws std::runtime_error

    Type type() const { return type_; }
    bool IsObject() const { return type_ == Type::Object; }
    double Number(double fallback = 0) const { return type_ == Type::Number ? number_ : fallback; }
    bool Bool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    const std::string& String() const { return string_; }  // raw bytes (UTF-8 or CP932)
    const Json& operator[](const std::string& key) const;  // Null when absent
    const std::vector<std::pair<std::string, Json>>& Members() const { return members_; }  // file order
    const std::vector<Json>& Items() const { return items_; }
    // Objects: appends other's members whose keys this object lacks (e.g. ItemSeedParam + ItemSeedParamBOT).
    void Merge(const Json& other) {
        for (const auto& [k, v] : other.members_)
            if ((*this)[k].type() == Type::Null) members_.emplace_back(k, v);
    }

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> members_;
    friend class JsonParser;
};

// Reads a loose BFBR-or-plain JSON resource and parses it.
Json LoadJson(const std::filesystem::path& path);

}  // namespace hw
