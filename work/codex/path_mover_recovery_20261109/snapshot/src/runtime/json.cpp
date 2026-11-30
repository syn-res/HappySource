#include "json.h"

#include <cstdlib>
#include <stdexcept>

#include "bfbr.h"

namespace hw {

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    Json Document() {
        Json v = Value();
        Skip();
        if (p_ != s_.size()) Fail("trailing data");
        return v;
    }

private:
    [[noreturn]] void Fail(const char* what) const {
        throw std::runtime_error("json: " + std::string(what) + " at byte " + std::to_string(p_));
    }
    void Skip() {
        for (;;) {
            while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_;
            if (s_.compare(p_, 2, "//") == 0) {
                while (p_ < s_.size() && s_[p_] != '\n') ++p_;
            } else if (s_.compare(p_, 2, "/*") == 0) {
                size_t e = s_.find("*/", p_ + 2);
                if (e == std::string::npos) Fail("unterminated comment");
                p_ = e + 2;
            } else {
                return;
            }
        }
    }
    std::string Str() {
        if (s_[p_] != '"') Fail("expected string");
        std::string out;
        for (++p_; p_ < s_.size() && s_[p_] != '"'; ++p_) {
            if (s_[p_] == '\\' && p_ + 1 < s_.size()) {
                char c = s_[++p_];
                switch (c) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'u': out += '?'; p_ += 4; break;  // not needed by the tables we read
                    default: out += c;
                }
            } else {
                out += s_[p_];
            }
        }
        if (p_ >= s_.size()) Fail("unterminated string");
        ++p_;
        return out;
    }
    Json Value() {
        Skip();
        if (p_ >= s_.size()) Fail("unexpected end");
        Json v;
        char c = s_[p_];
        if (c == '{') {
            v.type_ = Json::Type::Object;
            ++p_;
            Skip();
            if (s_[p_] == '}') { ++p_; return v; }
            for (;;) {
                Skip();
                std::string key = Str();
                Skip();
                if (s_[p_++] != ':') Fail("expected ':'");
                v.members_.emplace_back(std::move(key), Value());
                Skip();
                if (s_[p_] == ',') { ++p_; continue; }
                if (s_[p_] == '}') { ++p_; return v; }
                Fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            v.type_ = Json::Type::Array;
            ++p_;
            Skip();
            if (s_[p_] == ']') { ++p_; return v; }
            for (;;) {
                v.items_.push_back(Value());
                Skip();
                if (s_[p_] == ',') { ++p_; continue; }
                if (s_[p_] == ']') { ++p_; return v; }
                Fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            v.type_ = Json::Type::String;
            v.string_ = Str();
            return v;
        }
        if (s_.compare(p_, 4, "true") == 0) { p_ += 4; v.type_ = Json::Type::Bool; v.bool_ = true; return v; }
        if (s_.compare(p_, 5, "false") == 0) { p_ += 5; v.type_ = Json::Type::Bool; return v; }
        if (s_.compare(p_, 4, "null") == 0) { p_ += 4; return v; }
        char* end = nullptr;
        v.number_ = std::strtod(s_.c_str() + p_, &end);
        if (end == s_.c_str() + p_) Fail("unexpected character");
        v.type_ = Json::Type::Number;
        p_ = size_t(end - s_.c_str());
        return v;
    }

    const std::string& s_;
    size_t p_ = 0;
};

Json Json::Parse(const std::string& text) {
    size_t start = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;  // UTF-8 BOM
    std::string body = text.substr(start);
    return JsonParser(body).Document();
}

const Json& Json::operator[](const std::string& key) const {
    static const Json kNull;
    for (const auto& [k, v] : members_)
        if (k == key) return v;
    return kNull;
}

Json LoadJson(const std::filesystem::path& path) {
    Bytes raw = ReadResource(path);
    return Json::Parse(std::string(raw.begin(), raw.end()));
}

}  // namespace hw
