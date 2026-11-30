#include "as2.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <regex>
#include <stdexcept>
#include <unordered_map>

namespace hw {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr size_t kMaxInstructions = 2000000;  // per top-level entry; protects the game from runaway scripts
constexpr int kMaxDepth = 96;

struct As2Throw {
    As2Value value;
};

std::unordered_map<As2Object*, As2Ref>* g_clipObjects = nullptr;  // instance-bound objects kept alive

void Unbind(void* script) {
    auto* o = static_cast<As2Object*>(script);
    o->clip = nullptr;
    if (g_clipObjects) g_clipObjects->erase(o);
}

std::string NumberToString(double n) {
    if (std::isnan(n)) return "NaN";
    if (std::isinf(n)) return n > 0 ? "Infinity" : "-Infinity";
    if (n == std::floor(n) && std::fabs(n) < 1e15) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f", n);
        return buf;
    }
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.15g", n);
    return buf;
}

int32_t ToInt32(double n) {  // ECMA-262 9.5
    if (!std::isfinite(n)) return 0;
    const double t = std::fmod(std::trunc(n), 4294967296.0);
    const double u = t < 0 ? t + 4294967296.0 : t;
    return int32_t(uint32_t(u));
}

bool IsIndex(const std::string& s, size_t& out) {
    if (s.empty() || s.size() > 9) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    out = size_t(std::stoul(s));
    return true;
}

const char* const kPropNames[] = {"_x", "_y", "_xscale", "_yscale", "_currentframe", "_totalframes", "_alpha",
                                  "_visible", "_width", "_height", "_rotation", "_target", "_framesloaded", "_name",
                                  "_droptarget", "_url", "_highquality", "_focusrect", "_soundbuftime", "_quality",
                                  "_xmouse", "_ymouse"};

int PropIndex(const std::string& name) {
    for (int i = 0; i < 22; ++i)
        if (name == kPropNames[i]) return i;
    return -1;
}

std::string StripHtml(const std::string& s) {
    // htmlText as runtime markup: keep <font ...>, drop paragraph-level tags, decode entities.
    std::string t = std::regex_replace(s, std::regex(R"(<(/?)(p|br|b|i|u|textformat|li|span)[^>]*>)"), "");
    t = std::regex_replace(t, std::regex(R"( (face|letterSpacing|kerning)=\"[^\"]*\")"), "");
    t = std::regex_replace(t, std::regex("&lt;"), "<");
    t = std::regex_replace(t, std::regex("&gt;"), ">");
    t = std::regex_replace(t, std::regex("&quot;"), "\"");
    t = std::regex_replace(t, std::regex("&amp;"), "&");
    return t;
}

std::wstring Widen(const std::string& s) {  // UTF-8 -> UTF-16
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        uint32_t cp = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) cp = c & (0x3F >> extra);
        for (int k = 1; k <= extra && i + k < s.size(); ++k) cp = cp << 6 | (s[i + k] & 0x3F);
        i += 1 + extra;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            w += wchar_t(0xD800 + (cp >> 10));
            w += wchar_t(0xDC00 + (cp & 0x3FF));
        } else {
            w += wchar_t(cp);
        }
    }
    return w;
}

std::string Narrow(const std::wstring& w) {  // UTF-16 -> UTF-8
    std::string s;
    for (wchar_t c : w) {
        uint32_t cp = uint32_t(c);
        if (cp < 0x80) s += char(cp);
        else if (cp < 0x800) s += char(0xC0 | cp >> 6), s += char(0x80 | (cp & 0x3F));
        else s += char(0xE0 | cp >> 12), s += char(0x80 | (cp >> 6 & 0x3F)), s += char(0x80 | (cp & 0x3F));
    }
    return s;
}

}  // namespace

struct As2Vm::Frame {
    As2Value self;
    SgfxInstance* target = nullptr;
    std::vector<As2Ref> scope;  // outermost first
    As2Ref locals;              // activation object (null on timelines: locals go to the clip)
    std::vector<As2Value> regs;
    std::vector<std::string> constants;
    std::vector<As2Value> stack;
    As2Value super;
    bool returned = false;
    As2Value result;
};

As2Vm::As2Vm(SgfxPlayer& player) : player_(player) {
    static std::unordered_map<As2Object*, As2Ref> clipObjects;
    g_clipObjects = &clipObjects;
    g_sgfxUnbind = &Unbind;
    objectProto_ = std::make_shared<As2Object>();
    functionProto_ = NewObject(objectProto_);
    arrayProto_ = NewObject(objectProto_);
    stringProto_ = NewObject(objectProto_);
    clipProto_ = NewObject(objectProto_);
    textProto_ = NewObject(objectProto_);
    global_ = NewObject(objectProto_);
    InstallNatives();
    player_.onCreate = [this](SgfxInstance& inst) { BindClass(inst); };
    player_.onPrepare = [this](SgfxInstance& inst) { AttachClassPrototype(inst); };
    player_.onFrameActions = [this](SgfxInstance& clip, const Bytes& code) { RunActions(clip, code); };
}

As2Ref As2Vm::NewObject(As2Ref proto) {
    auto o = std::make_shared<As2Object>();
    o->proto = proto ? proto : objectProto_;
    return o;
}

As2Ref As2Vm::NewArray(std::vector<As2Value> items) {
    auto o = NewObject(arrayProto_);
    o->isArray = true;
    o->array = std::move(items);
    return o;
}

As2Ref As2Vm::NewNative(As2Native fn) {
    auto o = NewObject(functionProto_);
    o->function = std::make_shared<As2Function>();
    o->function->native = std::move(fn);
    return o;
}

As2Ref As2Vm::ClipObject(SgfxInstance& inst) {
    if (inst.script) {
        auto* raw = static_cast<As2Object*>(inst.script);
        auto it = g_clipObjects->find(raw);
        if (it != g_clipObjects->end()) return it->second;
    }
    auto o = NewObject(inst.kind == SgfxInstance::Kind::Text ? textProto_ : clipProto_);
    o->clip = &inst;
    inst.script = o.get();
    (*g_clipObjects)[o.get()] = o;
    return o;
}

// The registered class of an instance's symbol (undefined if none).
As2Value As2Vm::ClassOf(const SgfxInstance& inst) {
    As2Value ctor;
    if (!inst.character) return ctor;
    if (auto byId = registryById_.find(inst.character); byId != registryById_.end()) return byId->second;
    for (const auto& [name, id] : player_.movie().exports)
        if (id == inst.character)
            if (auto reg = registry_.find(name); reg != registry_.end()) return reg->second;
    return ctor;
}

// Flash order for a placed instance of an AS2 class: the class prototype is attached first, then the placement's
// construct / initialize clip actions set the component parameters (through the class's setters), then the
// constructor runs (BindClass). Without the prototype first, parameters become plain properties shadowing accessors.
void As2Vm::AttachClassPrototype(SgfxInstance& inst) {
    const As2Value ctor = ClassOf(inst);
    if (!ctor.IsObject()) return;
    const As2Value proto = Get(ctor, "prototype");
    if (proto.IsObject()) ClipObject(inst)->proto = proto.o;
}

void As2Vm::BindClass(SgfxInstance& inst) {
    As2Ref obj = ClipObject(inst);
    // Object.registerClass: the symbol's exported name selects the class; its constructor runs on the instance.
    // Registrations are kept by character id (export names are per movie once imports are linked).
    if (!inst.character) return;
    As2Value ctor;
    if (auto byId = registryById_.find(inst.character); byId != registryById_.end()) ctor = byId->second;
    else
        for (const auto& [name, id] : player_.movie().exports)
            if (id == inst.character)
                if (auto reg = registry_.find(name); reg != registry_.end()) {
                    ctor = reg->second;
                    break;
                }
    if (!ctor.IsObject()) return;
    const As2Value proto = Get(ctor, "prototype");
    if (proto.IsObject()) obj->proto = proto.o;
    try {
        Call(ctor, As2Value::Obj(obj), {});
    } catch (const As2Throw&) {
        ++errors;
    }
    pendingLoads_.push_back(obj);  // onLoad after the frame's actions (FlushLoads)
}

// MovieClip onLoad for instances bound to a class, after the frame they appeared on has run its actions (Flash
// order: constructor, first frame actions, onLoad). CLIK's UIComponent.onLoad -> configUI sets `initialized`.
void As2Vm::FlushLoads() {
    while (!pendingLoads_.empty()) {
        std::vector<As2Ref> batch;
        batch.swap(pendingLoads_);
        for (const As2Ref& o : batch) {
            if (!o->clip) continue;
            const As2Value self = As2Value::Obj(o);
            const As2Value fn = Get(self, "onLoad");
            if (!fn.IsObject()) continue;
            instructions = 0;
            try {
                Call(fn, self, {});
            } catch (...) {
                ++errors;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------- conversions

As2Value As2Vm::ToPrimitive(const As2Value& v) {
    if (!v.IsObject()) return v;
    if (v.o->clip) return As2Value::Str(ToString(v));
    As2Value valueOf = Get(v, "valueOf");
    if (valueOf.IsObject() && valueOf.o->function) {
        As2Value r = Call(valueOf, v, {});
        if (!r.IsObject()) return r;
    }
    return As2Value::Str(ToString(v));
}

double As2Vm::ToNumber(const As2Value& v) {
    switch (v.type) {
        case As2Value::Type::Undefined: return kNaN;
        case As2Value::Type::Null: return 0;
        case As2Value::Type::Bool: return v.b ? 1 : 0;
        case As2Value::Type::Number: return v.n;
        case As2Value::Type::String: {
            const std::string& s = v.s;
            size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
            if (a == std::string::npos) return 0;
            const std::string t = s.substr(a, b - a + 1);
            try {
                size_t used = 0;
                double d = t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X') ? double(std::stoll(t, &used, 16))
                                                                                        : std::stod(t, &used);
                return used == t.size() ? d : kNaN;
            } catch (...) {
                return kNaN;
            }
        }
        case As2Value::Type::Object: return ToNumber(ToPrimitive(v));
    }
    return kNaN;
}

bool As2Vm::ToBool(const As2Value& v) {
    switch (v.type) {
        case As2Value::Type::Undefined: case As2Value::Type::Null: return false;
        case As2Value::Type::Bool: return v.b;
        case As2Value::Type::Number: return v.n != 0 && !std::isnan(v.n);
        case As2Value::Type::String: return !v.s.empty();
        case As2Value::Type::Object: return true;
    }
    return false;
}

std::string As2Vm::ToString(const As2Value& v) {
    switch (v.type) {
        case As2Value::Type::Undefined: return "undefined";
        case As2Value::Type::Null: return "null";
        case As2Value::Type::Bool: return v.b ? "true" : "false";
        case As2Value::Type::Number: return NumberToString(v.n);
        case As2Value::Type::String: return v.s;
        case As2Value::Type::Object: {
            if (v.o->clip) {
                std::string p = v.o->clip->Path();
                return p.empty() ? "_level0" : "_level0." + p;
            }
            if (v.o->isArray) {
                std::string s;
                for (size_t i = 0; i < v.o->array.size(); ++i) s += (i ? "," : "") + ToString(v.o->array[i]);
                return s;
            }
            if (v.o->function) return "[type Function]";
            As2Value ts = Get(v, "toString");
            if (ts.IsObject() && ts.o->function && !ts.o->function->native) {
                As2Value r = Call(ts, v, {});
                if (!r.IsObject()) return ToString(r);
            }
            if (v.o->props.count("__value")) return ToString(v.o->props["__value"]);
            return "[object Object]";
        }
    }
    return "";
}

bool As2Vm::Equals(const As2Value& a, const As2Value& b) {
    using T = As2Value::Type;
    const bool aNil = a.type == T::Undefined || a.type == T::Null, bNil = b.type == T::Undefined || b.type == T::Null;
    if (aNil || bNil) return aNil && bNil;
    if (a.type == b.type) {
        switch (a.type) {
            case T::Bool: return a.b == b.b;
            case T::Number: return a.n == b.n;
            case T::String: return a.s == b.s;
            case T::Object: return a.o == b.o;
            default: return true;
        }
    }
    if (a.type == T::Object && b.type == T::Object) return a.o == b.o;
    if (a.type == T::Object) return Equals(ToPrimitive(a), b);
    if (b.type == T::Object) return Equals(a, ToPrimitive(b));
    return ToNumber(a) == ToNumber(b);
}

// ---------------------------------------------------------------------------------------------- properties

As2Value As2Vm::Get(const As2Value& objv, const std::string& name) {
    if (objv.type == As2Value::Type::String) {
        if (name == "length") return As2Value::Num(double(Widen(objv.s).size()));
        auto it = stringProto_->props.find(name);
        return it != stringProto_->props.end() ? it->second : Get(As2Value::Obj(objectProto_), name);
    }
    if (objv.type == As2Value::Type::Number || objv.type == As2Value::Type::Bool) {
        if (name == "toString") return Get(As2Value::Obj(objectProto_), "toString");
        return {};
    }
    if (!objv.IsObject()) return {};
    As2Object* o = objv.o.get();
    if (o->superProto) {  // super.member: look up from the superclass prototype, bound to this
        As2Value v = Get(As2Value::Obj(o->superProto), name);
        return v;
    }
    if (o->isArray) {
        if (name == "length") return As2Value::Num(double(o->array.size()));
        size_t idx;
        if (IsIndex(name, idx)) return idx < o->array.size() ? o->array[idx] : As2Value{};
    }
    if (o->clip) {
        SgfxInstance& c = *o->clip;
        if (!name.empty() && name[0] == '_') {
            if (int idx = PropIndex(name); idx >= 0) return GetProp(&c, idx);
            if (name == "_parent") return c.parent ? As2Value::Obj(ClipObject(*c.parent)) : As2Value{};
            if (name == "_root") return As2Value::Obj(ClipObject(player_.Root()));
        }
        if (c.kind == SgfxInstance::Kind::Text) {
            if (name == "text" || name == "htmlText") {
                if (c.textSet) return As2Value::Str(Narrow(c.text));
                auto t = player_.movie().texts.find(c.character);
                return As2Value::Str(t != player_.movie().texts.end() ? t->second.text : "");
            }
            if (name == "length") return As2Value::Num(double(c.text.size()));
            if (name == "autoSize" && !o->props.count("autoSize")) {  // from DefineEditText unless a script set it
                auto t = player_.movie().texts.find(c.character);
                if (t == player_.movie().texts.end() || !t->second.autoSize) return As2Value::Str("none");
                const int al = t->second.align;
                return As2Value::Str(al == 1 ? "right" : al == 2 ? "center" : "left");
            }
            if ((name == "textWidth" || name == "textHeight") && onMeasureText) {  // pixels of the shown (translated) text
                float w = 0, h = 0;
                if (onMeasureText(c, w, h)) return As2Value::Num(name == "textWidth" ? w : h);
            }
        }
    }
    for (As2Object* p = o; p; p = p->proto.get()) {
        auto acc = p->accessors.find(name);
        if (acc != p->accessors.end())
            return acc->second.first.IsObject() ? CallAccessor(acc->second.first, objv, p, {}) : As2Value{};
        auto it = p->props.find(name);
        if (it != p->props.end()) return it->second;
        if (p == o && o->clip) {  // instance names are properties of their timeline
            if (SgfxInstance* child = o->clip->Child(name)) return As2Value::Obj(ClipObject(*child));
        }
        if (name == "__proto__" && p == o) return As2Value::Obj(o->proto);
    }
    return {};
}

// An addProperty getter / setter runs as a method of the prototype it was found on: super inside it resolves from
// that prototype (as CallMethod binds __home), so subclass accessors reach super.__set__x / super.__get__x.
As2Value As2Vm::CallAccessor(const As2Value& fn, const As2Value& self, As2Object* owner, const std::vector<As2Value>& args) {
    As2Ref home;
    if (self.IsObject())
        for (As2Object* q = self.o.get(); q && !home; q = q->proto.get()) {
            if (q == owner) home = self.o;
            else if (q->proto.get() == owner) home = q->proto;
        }
    if (!home || !fn.IsObject() || !fn.o->function) return Call(fn, self, args);
    As2Value saved = fn.o->props.count("__home") ? fn.o->props["__home"] : As2Value{};
    fn.o->props["__home"] = As2Value::Obj(home);
    As2Value r = Call(fn, self, args);
    if (saved.IsUndefined()) fn.o->props.erase("__home");
    else fn.o->props["__home"] = saved;
    return r;
}

void As2Vm::Set(const As2Value& objv, const std::string& name, const As2Value& v) {
    if (!objv.IsObject()) return;
    As2Object* o = objv.o.get();
    if (name == "__proto__") {
        o->proto = v.IsObject() ? v.o : nullptr;
        return;
    }
    if (o->isArray) {
        size_t idx;
        if (name == "length") {
            o->array.resize(size_t(std::max(0.0, ToNumber(v))));
            return;
        }
        if (IsIndex(name, idx)) {
            if (idx >= o->array.size()) o->array.resize(idx + 1);
            o->array[idx] = v;
            return;
        }
    }
    if (o->clip) {
        SgfxInstance& c = *o->clip;
        if (!name.empty() && name[0] == '_') {
            if (int idx = PropIndex(name); idx >= 0) {
                SetProp(&c, idx, v);
                return;
            }
        }
        if (c.kind == SgfxInstance::Kind::Text && (name == "text" || name == "htmlText")) {
            c.text = Widen(name == "htmlText" ? StripHtml(ToString(v)) : ToString(v));
            c.textSet = true;
            return;
        }
    }
    for (As2Object* p = o; p; p = p->proto.get()) {
        auto acc = p->accessors.find(name);
        if (acc != p->accessors.end()) {
            if (acc->second.second.IsObject()) CallAccessor(acc->second.second, objv, p, {v});
            return;
        }
    }
    o->props[name] = v;
}

As2Value As2Vm::GetProp(SgfxInstance* c, int index) {
    if (!c) return {};
    const SgfxMatrix& m = c->matrix;
    switch (index) {
        case 0: return As2Value::Num(m.tx / 20.0);
        case 1: return As2Value::Num(m.ty / 20.0);
        case 2: return As2Value::Num(std::hypot(m.a, m.b) * 100);
        case 3: return As2Value::Num(std::hypot(m.c, m.d) * 100);
        case 4: return As2Value::Num(c->frame + 1);
        case 5: case 12: return As2Value::Num(c->TotalFrames());
        case 6: return As2Value::Num(c->cxform.mult[3] * 100);
        case 7: return As2Value::Bool(c->visible);
        case 8: case 9: {  // bounds from the movie's shapes (first level; approximate)
            float w = 0, h = 0;
            if (c->kind == SgfxInstance::Kind::Shape) {
                const auto& b = player_.movie().shapes.at(c->character).bounds;
                w = (b.xmax - b.xmin) / 20, h = (b.ymax - b.ymin) / 20;
            } else if (c->kind == SgfxInstance::Kind::Text) {
                auto t = player_.movie().texts.find(c->character);
                if (c->hasTextBounds)
                    w = (c->textBounds.xmax - c->textBounds.xmin) / 20, h = (c->textBounds.ymax - c->textBounds.ymin) / 20;
                else if (t != player_.movie().texts.end())
                    w = (t->second.bounds.xmax - t->second.bounds.xmin) / 20, h = (t->second.bounds.ymax - t->second.bounds.ymin) / 20;
            } else {
                // Graphics at every depth (shapes through nested clips; CLIK sliders read their track width from it),
                // text fields excluded. APPROXIMATION: Flash also counts text fields, but with them the key-help
                // buttons' CLIK draw (_width = __width, run while their labels are still empty) rescales them, and
                // KeyHelp.Core's defaultRect_ (its _width at construction: 1001 units of 460-wide text boxes) moves
                // the list off screen. Our invalidate/draw timing differs from Flash there (docs/UI_REBUILD.md).
                if (SgfxRect b; GraphicBounds(*c, b)) w = (b.xmax - b.xmin) / 20, h = (b.ymax - b.ymin) / 20;
            }
            const float sx = std::hypot(m.a, m.b), sy = std::hypot(m.c, m.d);
            return As2Value::Num(index == 8 ? w * sx : h * sy);
        }
        case 10: return As2Value::Num(std::atan2(m.b, m.a) * 180 / 3.14159265358979);
        case 11: {
            std::string p = c->Path();
            for (auto& ch : p) if (ch == '.') ch = '/';
            return As2Value::Str("/" + p);
        }
        case 13: return As2Value::Str(c->name);
        case 16: return As2Value::Num(1);
        case 19: return As2Value::Str("HIGH");
        default: return As2Value::Num(0);
    }
}

void As2Vm::SetProp(SgfxInstance* c, int index, const As2Value& v) {
    if (!c) return;
    SgfxMatrix& m = c->matrix;
    const double n = ToNumber(v);
    auto rebuild = [&](double sx, double sy, double rotDeg) {
        const double r = rotDeg * 3.14159265358979 / 180;
        m.a = float(std::cos(r) * sx), m.b = float(std::sin(r) * sx);
        m.c = float(-std::sin(r) * sy), m.d = float(std::cos(r) * sy);
    };
    const double sx = std::hypot(m.a, m.b), sy = std::hypot(m.c, m.d), rot = std::atan2(m.b, m.a) * 180 / 3.14159265358979;
    switch (index) {
        case 0: if (!std::isnan(n)) m.tx = float(n * 20); break;
        case 1: if (!std::isnan(n)) m.ty = float(n * 20); break;
        case 2: if (!std::isnan(n)) rebuild(n / 100, sy, rot); break;
        case 3: if (!std::isnan(n)) rebuild(sx, n / 100, rot); break;
        case 6: if (!std::isnan(n)) c->cxform.mult[3] = float(n / 100); break;
        case 7: c->visible = ToBool(v); break;
        case 8: case 9: {
            if (c->kind == SgfxInstance::Kind::Text && !std::isnan(n) && n >= 0) {  // TextField: resize the box
                if (!c->hasTextBounds) {
                    auto t = player_.movie().texts.find(c->character);
                    if (t == player_.movie().texts.end()) break;
                    c->textBounds = t->second.bounds, c->hasTextBounds = true;
                }
                const double s = index == 8 ? sx : sy;
                if (s > 1e-6) {
                    if (index == 8) c->textBounds.xmax = c->textBounds.xmin + float(n * 20 / s);
                    else c->textBounds.ymax = c->textBounds.ymin + float(n * 20 / s);
                }
                break;
            }
            const double cur = ToNumber(GetProp(c, index));
            if (cur > 0 && !std::isnan(n)) {
                if (index == 8) rebuild(sx * n / cur, sy, rot);
                else rebuild(sx, sy * n / cur, rot);
            }
            break;
        }
        case 10: if (!std::isnan(n)) rebuild(sx, sy, n); break;
        case 13: c->name = ToString(v); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------- calls

As2Value As2Vm::Call(const As2Value& fnv, const As2Value& self, const std::vector<As2Value>& args) {
    if (!fnv.IsObject() || !fnv.o->function) return {};
    As2Function& fn = *fnv.o->function;
    if (fn.native) return fn.native(*this, self, args);
    if (depth_ >= kMaxDepth) {
        ++errors;
        return {};
    }
    Frame f;
    f.self = self;
    f.target = fn.target;
    if (self.IsObject() && self.o->clip) f.target = self.o->clip;
    f.scope = fn.scope;
    f.locals = NewObject();
    f.locals->proto = nullptr;
    f.scope.push_back(f.locals);
    f.constants = fn.constants;
    f.regs.assign(size_t(std::max(fn.registers, 4)) + 1, As2Value{});
    As2Ref argsArray = NewArray(args);
    argsArray->props["callee"] = fnv;
    // super: the prototype above the constructor's / method owner's prototype
    As2Value ctor = fnv;
    As2Value proto = Get(ctor, "prototype");
    As2Ref home = fnv.o->props.count("__home") && fnv.o->props["__home"].IsObject() ? fnv.o->props["__home"].o : nullptr;
    if (!home && proto.IsObject()) home = proto.o;
    if (home && home->proto) {
        auto sup = std::make_shared<As2Object>();
        sup->superProto = home->proto;
        As2Value sc = home->props.count("__constructor__") ? home->props["__constructor__"] : As2Value{};
        if (!sc.IsObject()) sc = Get(As2Value::Obj(home->proto), "constructor");
        sup->superCtor = sc.IsObject() ? sc.o : nullptr;
        sup->superThis = self;
        f.super = As2Value::Obj(sup);
    }
    if (fn.v2) {
        int r = 1;
        if (fn.flags & 0x0001) f.regs[r++] = self;
        if (fn.flags & 0x0004) f.regs[r++] = As2Value::Obj(argsArray);
        if (fn.flags & 0x0010) f.regs[r++] = f.super;
        if (fn.flags & 0x0040) f.regs[r++] = As2Value::Obj(ClipObject(player_.Root()));
        if (fn.flags & 0x0080) f.regs[r++] = f.target && f.target->parent ? As2Value::Obj(ClipObject(*f.target->parent)) : As2Value{};
        if (fn.flags & 0x0100) f.regs[r++] = As2Value::Obj(global_);
        if (!(fn.flags & 0x0008)) f.locals->props["arguments"] = As2Value::Obj(argsArray);
    } else {
        f.locals->props["arguments"] = As2Value::Obj(argsArray);
    }
    for (size_t i = 0; i < fn.params.size(); ++i) {
        const As2Value a = i < args.size() ? args[i] : As2Value{};
        if (fn.v2 && fn.params[i].first > 0 && size_t(fn.params[i].first) < f.regs.size()) f.regs[fn.params[i].first] = a;
        else f.locals->props[fn.params[i].second] = a;
    }
    ++depth_;
    As2Value r;
    try {
        r = Execute(fn.code, 0, fn.code.size(), f);
    } catch (...) {
        --depth_;
        throw;
    }
    --depth_;
    return r;
}

As2Value As2Vm::CallMethod(const As2Value& obj, const std::string& name, const std::vector<As2Value>& args) {
    As2Value fn = Get(obj, name);
    return Call(fn, obj, args);
}

As2Value As2Vm::Construct(const As2Value& ctor, const std::vector<As2Value>& args) {
    if (!ctor.IsObject()) return {};
    As2Value proto = Get(ctor, "prototype");
    As2Ref obj = NewObject(proto.IsObject() ? proto.o : objectProto_);
    if (ctor.o->function && ctor.o->function->native) {
        As2Value r = ctor.o->function->native(*this, As2Value::Obj(obj), args);
        if (r.IsObject()) return r;
        return As2Value::Obj(obj);
    }
    obj->props["__constructor__"] = ctor;
    As2Value r = Call(ctor, As2Value::Obj(obj), args);
    obj->props.erase("__constructor__");
    return r.IsObject() ? r : As2Value::Obj(obj);
}

// ---------------------------------------------------------------------------------------------- scope

As2Value As2Vm::ResolvePath(Frame& f, const std::string& path) {
    // "a.b.c", "_root.x", "/a/b", "../x", "a:b" (variable on a target)
    std::string p = path;
    std::replace(p.begin(), p.end(), '/', '.');
    std::replace(p.begin(), p.end(), ':', '.');
    As2Value cur;
    size_t pos = 0;
    bool first = true;
    if (!p.empty() && p[0] == '.') {
        cur = As2Value::Obj(ClipObject(player_.Root()));
        pos = 1;
        first = false;
    }
    while (pos <= p.size()) {
        const size_t dot = p.find('.', pos);
        const std::string part = p.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        if (!part.empty()) {
            if (first) cur = Lookup(f, part), first = false;
            else if (part == "..") cur = cur.IsObject() && cur.o->clip && cur.o->clip->parent ? As2Value::Obj(ClipObject(*cur.o->clip->parent)) : As2Value{};
            else cur = Get(cur, part);
        }
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return cur;
}

As2Value As2Vm::Lookup(Frame& f, const std::string& name) {
    if (name.find_first_of("./:") != std::string::npos && name != "." && name.size() > 1) return ResolvePath(f, name);
    if (name == "this") return f.self;
    if (name == "_root" || name == "_level0") return As2Value::Obj(ClipObject(player_.Root()));
    if (name == "_global") return As2Value::Obj(global_);
    if (name == "_parent") return f.target && f.target->parent ? As2Value::Obj(ClipObject(*f.target->parent)) : As2Value{};
    if (name == "super") return f.super;
    for (auto it = f.scope.rbegin(); it != f.scope.rend(); ++it) {
        As2Object* o = it->get();
        for (As2Object* p = o; p; p = p->proto.get())
            if (p->props.count(name) || p->accessors.count(name)) return Get(As2Value::Obj(*it), name);
        if (o->clip && !name.empty() && (o->clip->Child(name) || (name[0] == '_' && PropIndex(name) >= 0)))
            return Get(As2Value::Obj(*it), name);
    }
    if (f.target) {
        As2Value t = As2Value::Obj(ClipObject(*f.target));
        As2Value v = Get(t, name);
        if (!v.IsUndefined()) return v;
    }
    auto g = global_->props.find(name);
    return g != global_->props.end() ? g->second : As2Value{};
}

void As2Vm::Assign(Frame& f, const std::string& name, const As2Value& v) {
    if (name.find_first_of("./:") != std::string::npos) {
        std::string p = name;
        std::replace(p.begin(), p.end(), '/', '.');
        std::replace(p.begin(), p.end(), ':', '.');
        const size_t dot = p.rfind('.');
        As2Value owner = ResolvePath(f, p.substr(0, dot));
        Set(owner, p.substr(dot + 1), v);
        return;
    }
    for (auto it = f.scope.rbegin(); it != f.scope.rend(); ++it) {
        for (As2Object* p = it->get(); p; p = p->proto.get())
            if (p->props.count(name) || p->accessors.count(name)) {
                Set(As2Value::Obj(*it), name, v);
                return;
            }
        // A clip in the scope chain (with (clip) { _x = 0; _width = w; }) always has its built-in properties, as
        // Lookup already assumes. Without this the writes fell through to the timeline: the CLIK dialog's
        // populateUI moved the dialog itself to (0, 0) and never sized its frame (dialogs drawn top-left).
        if (As2Object* o = it->get(); o->clip && !name.empty() && name[0] == '_' && PropIndex(name) >= 0) {
            Set(As2Value::Obj(*it), name, v);
            return;
        }
    }
    if (f.target) Set(As2Value::Obj(ClipObject(*f.target)), name, v);
}

SgfxInstance* As2Vm::TargetOf(Frame& f, const As2Value& v) {
    if (v.IsObject()) return v.o->clip;
    if (v.type == As2Value::Type::String) {
        if (v.s.empty()) return f.target;
        As2Value r = ResolvePath(f, v.s);
        return r.IsObject() ? r.o->clip : nullptr;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------------------------- execution

void As2Vm::RunInitActions() {
    const SgfxMovie& mv = player_.movie();
    for (size_t i = 0; i < mv.initActions.size(); ++i) {
        const Bytes& code = mv.initActions[i];
        initExports_ = i < mv.initExports.size() && !mv.initExports[i].empty() ? &mv.initExports[i] : nullptr;
        Frame f;
        f.target = &player_.Root();
        f.self = As2Value::Obj(ClipObject(player_.Root()));
        f.scope = {global_};
        f.regs.assign(5, As2Value{});
        instructions = 0;
        try {
            Execute(code, 0, code.size(), f);
        } catch (const As2Throw&) {
            ++errors;
        } catch (const std::exception& e) {
            ++errors;
            if (onTrace) onTrace(std::string("as2 init error: ") + e.what());
        }
    }
    initExports_ = nullptr;
}

void As2Vm::RunActions(SgfxInstance& clip, const Bytes& code) {
    Frame f;
    f.target = &clip;
    f.self = As2Value::Obj(ClipObject(clip));
    f.scope = {global_};
    f.regs.assign(5, As2Value{});
    instructions = 0;
    try {
        Execute(code, 0, code.size(), f);
    } catch (const As2Throw&) {
        ++errors;
    } catch (const std::exception& e) {
        ++errors;
        if (onTrace) onTrace(std::string("as2 error: ") + e.what());
    }
}

As2Value As2Vm::Execute(const Bytes& code, size_t start, size_t end, Frame& f) {
    struct ScriptScope {  // goto'd frames' actions run after the outermost script (SgfxPlayer::BeginScript)
        SgfxPlayer& p;
        explicit ScriptScope(SgfxPlayer& player) : p(player) { p.BeginScript(); }
        ~ScriptScope() { p.EndScript(); }
    } scope(player_);
    auto& st = f.stack;
    auto pop = [&]() {
        if (st.empty()) return As2Value{};
        As2Value v = std::move(st.back());
        st.pop_back();
        return v;
    };
    auto u16 = [&](size_t at) { return uint16_t(code[at] | code[at + 1] << 8); };
    auto cstr = [&](size_t& at, size_t limit) {
        std::string s;
        while (at < limit && code[at]) s += char(code[at++]);
        ++at;
        return s;
    };
    auto popArgs = [&](size_t n) {
        std::vector<As2Value> a;
        for (size_t i = 0; i < n && !st.empty(); ++i) a.push_back(pop());
        return a;
    };
    auto clipOf = [&](SgfxInstance* t) { return t ? As2Value::Obj(ClipObject(*t)) : As2Value{}; };
    SgfxInstance* const original = f.target;

    size_t pc = start;
    while (pc < end && !f.returned) {
        if (++instructions > kMaxInstructions) throw std::runtime_error("instruction budget exceeded");
        const uint8_t op = code[pc];
        size_t len = 0, data = pc + 1;
        if (op >= 0x80) {
            if (pc + 3 > end) break;
            len = u16(pc + 1);
            data = pc + 3;
        }
        size_t next = data + len;
        if (next > end) break;
        switch (op) {
            case 0x00: return {};
            case 0x04: if (f.target) player_.GotoFrame(*f.target, f.target->frame + 1, false); break;
            case 0x05: if (f.target) player_.GotoFrame(*f.target, std::max(0, f.target->frame - 1), false); break;
            case 0x06: if (f.target) f.target->playing = true; break;
            case 0x07: if (f.target) f.target->playing = false; break;
            case 0x08: case 0x09: break;
            case 0x0A: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Num(a + b)); break; }
            case 0x0B: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Num(a - b)); break; }
            case 0x0C: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Num(a * b)); break; }
            case 0x0D: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Num(a / b)); break; }
            case 0x0E: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Bool(a == b)); break; }
            case 0x0F: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Bool(a < b)); break; }
            case 0x10: { bool b = ToBool(pop()), a = ToBool(pop()); st.push_back(As2Value::Bool(a && b)); break; }
            case 0x11: { bool b = ToBool(pop()), a = ToBool(pop()); st.push_back(As2Value::Bool(a || b)); break; }
            case 0x12: st.push_back(As2Value::Bool(!ToBool(pop()))); break;
            case 0x13: { std::string b = ToString(pop()), a = ToString(pop()); st.push_back(As2Value::Bool(a == b)); break; }
            case 0x14: case 0x31: st.push_back(As2Value::Num(double(Widen(ToString(pop())).size()))); break;
            case 0x15: case 0x35: {
                int count = int(ToNumber(pop())), index = int(ToNumber(pop()));
                std::wstring s = Widen(ToString(pop()));
                index = std::max(1, index) - 1;
                st.push_back(As2Value::Str(index < int(s.size()) ? Narrow(s.substr(index, std::max(0, count))) : ""));
                break;
            }
            case 0x17: pop(); break;
            case 0x18: { double n = ToNumber(pop()); st.push_back(As2Value::Num(std::isnan(n) ? 0 : std::trunc(n))); break; }
            case 0x1C: { As2Value name = pop(); st.push_back(Lookup(f, ToString(name))); break; }
            case 0x1D: { As2Value v = pop(); Assign(f, ToString(pop()), v); break; }
            case 0x20: {  // SetTarget2
                As2Value t = pop();
                SgfxInstance* tt = (t.type == As2Value::Type::String && t.s.empty()) ? original : TargetOf(f, t);
                f.target = tt ? tt : original;
                break;
            }
            case 0x21: { std::string b = ToString(pop()), a = ToString(pop()); st.push_back(As2Value::Str(a + b)); break; }
            case 0x22: {
                int idx = int(ToNumber(pop()));
                SgfxInstance* t = TargetOf(f, pop());
                st.push_back(GetProp(t, idx));
                break;
            }
            case 0x23: {
                As2Value v = pop();
                int idx = int(ToNumber(pop()));
                SgfxInstance* t = TargetOf(f, pop());
                SetProp(t, idx, v);
                break;
            }
            case 0x24: pop(), pop(), pop(); break;  // CloneSprite (unused by the movies)
            case 0x25: { SgfxInstance* t = TargetOf(f, pop()); if (t && !t->fromTimeline) player_.Remove(*t); break; }
            case 0x26: { As2Value v = pop(); if (onTrace) onTrace(ToString(v)); break; }
            case 0x27: { pop(); if (ToBool(pop())) pop(), pop(), pop(), pop(); break; }  // StartDrag
            case 0x28: break;
            case 0x29: { std::string b = ToString(pop()), a = ToString(pop()); st.push_back(As2Value::Bool(a < b)); break; }
            case 0x2A: throw As2Throw{pop()};
            case 0x2B: {  // CastOp: object, constructor
                As2Value obj = pop(), ctor = pop();
                As2Value proto = Get(ctor, "prototype");
                bool ok = false;
                if (obj.IsObject() && proto.IsObject())
                    for (As2Object* p = obj.o->proto.get(); p && !ok; p = p->proto.get()) ok = p == proto.o.get();
                st.push_back(ok ? obj : As2Value::Null());
                break;
            }
            case 0x2C: {  // ImplementsOp: constructor, count, interfaces
                As2Value ctor = pop();
                int n = int(ToNumber(pop()));
                std::vector<As2Value> ifs = popArgs(size_t(std::max(0, n)));
                As2Value proto = Get(ctor, "prototype");
                if (proto.IsObject()) proto.o->props["__interfaces"] = As2Value::Obj(NewArray(ifs));
                break;
            }
            case 0x30: { int n = int(ToNumber(pop())); st.push_back(As2Value::Num(n > 0 ? std::rand() % n : 0)); break; }
            case 0x32: case 0x36: { std::wstring s = Widen(ToString(pop())); st.push_back(As2Value::Num(s.empty() ? 0 : s[0])); break; }
            case 0x33: case 0x37: { std::wstring w(1, wchar_t(ToNumber(pop()))); st.push_back(As2Value::Str(Narrow(w))); break; }
            case 0x34: {  // getTimer(): movie time in ms, as the global getTimer (frames advance it, live or headless)
                st.push_back(As2Value::Num(double(time_ * 1000)));
                break;
            }
            case 0x3A: {  // Delete obj.name
                std::string name = ToString(pop());
                As2Value obj = pop();
                bool ok = obj.IsObject() && obj.o->props.erase(name) > 0;
                st.push_back(As2Value::Bool(ok));
                break;
            }
            case 0x3B: {  // Delete2 name
                std::string name = ToString(pop());
                bool ok = false;
                for (auto it = f.scope.rbegin(); it != f.scope.rend() && !ok; ++it) ok = (*it)->props.erase(name) > 0;
                st.push_back(As2Value::Bool(ok));
                break;
            }
            case 0x3C: {  // DefineLocal name = value
                As2Value v = pop();
                std::string name = ToString(pop());
                if (f.locals) f.locals->props[name] = v;
                else Assign(f, name, v);
                break;
            }
            case 0x3D: {  // CallFunction
                std::string name = ToString(pop());
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                std::vector<As2Value> a = popArgs(n);
                As2Value fn = Lookup(f, name);
                // A function called by name that lives on the current timeline itself runs with that timeline as
                // `this` (timeline code like the inventory's dispatchEvent({type: "end"}) needs it). Functions found
                // elsewhere on the scope chain (_global helpers ...) keep the previous undefined `this`, which the
                // menu movies depend on (a blanket `this` broke the Play menu).
                As2Value self;
                if (f.target) {
                    const As2Value clip = As2Value::Obj(ClipObject(*f.target));
                    const As2Value own = Get(clip, name);
                    if (own.IsObject() && fn.IsObject() && own.o == fn.o) self = clip;
                }
                st.push_back(Call(fn, self, a));
                break;
            }
            case 0x3E: f.result = pop(); f.returned = true; break;
            case 0x3F: { double b = ToNumber(pop()), a = ToNumber(pop()); st.push_back(As2Value::Num(std::fmod(a, b))); break; }
            case 0x40: {  // NewObject
                std::string name = ToString(pop());
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                std::vector<As2Value> a = popArgs(n);
                st.push_back(Construct(Lookup(f, name), a));
                break;
            }
            case 0x41: {  // DefineLocal2 name (undefined)
                std::string name = ToString(pop());
                if (f.locals) {
                    if (!f.locals->props.count(name)) f.locals->props[name] = {};
                } else if (f.target && !Get(As2Value::Obj(ClipObject(*f.target)), name).IsObject()) {
                    // timeline-level var: nothing to do until assigned
                }
                break;
            }
            case 0x42: {  // InitArray
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                st.push_back(As2Value::Obj(NewArray(popArgs(n))));
                break;
            }
            case 0x43: {  // InitObject
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                As2Ref o = NewObject();
                for (size_t i = 0; i < n; ++i) {
                    As2Value v = pop();
                    o->props[ToString(pop())] = v;
                }
                st.push_back(As2Value::Obj(o));
                break;
            }
            case 0x44: {  // TypeOf
                As2Value v = pop();
                const char* t = "undefined";
                switch (v.type) {
                    case As2Value::Type::Null: t = "null"; break;
                    case As2Value::Type::Bool: t = "boolean"; break;
                    case As2Value::Type::Number: t = "number"; break;
                    case As2Value::Type::String: t = "string"; break;
                    case As2Value::Type::Object:
                        t = v.o->clip ? (v.o->clip->kind == SgfxInstance::Kind::Text ? "object" : "movieclip")
                                      : v.o->function ? "function" : "object";
                        break;
                    default: break;
                }
                st.push_back(As2Value::Str(t));
                break;
            }
            case 0x45: { As2Value v = pop(); st.push_back(v.IsObject() && v.o->clip ? GetProp(v.o->clip, 11) : As2Value{}); break; }
            case 0x46: case 0x55: {  // Enumerate (name) / Enumerate2 (object)
                As2Value obj = op == 0x46 ? Lookup(f, ToString(pop())) : pop();
                st.push_back(As2Value::Null());
                if (obj.IsObject()) {
                    std::vector<std::string> keys;
                    for (As2Object* p = obj.o.get(); p; p = p->proto.get()) {
                        if (p == objectProto_.get() || p == arrayProto_.get() || p == functionProto_.get() ||
                            p == clipProto_.get() || p == textProto_.get())
                            break;
                        for (const auto& [k, v] : p->props)
                            if (k.rfind("__", 0) != 0 && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
                    }
                    if (obj.o->isArray)
                        for (size_t i = 0; i < obj.o->array.size(); ++i) keys.push_back(std::to_string(i));
                    if (obj.o->clip)
                        for (const auto& [d, ch] : obj.o->clip->children)
                            if (!ch->name.empty()) keys.push_back(ch->name);
                    for (auto& k : keys) st.push_back(As2Value::Str(k));
                }
                break;
            }
            case 0x47: {  // Add2
                As2Value b = ToPrimitive(pop()), a = ToPrimitive(pop());
                if (a.type == As2Value::Type::String || b.type == As2Value::Type::String)
                    st.push_back(As2Value::Str(ToString(a) + ToString(b)));
                else
                    st.push_back(As2Value::Num(ToNumber(a) + ToNumber(b)));
                break;
            }
            case 0x48: case 0x67: {  // Less2 / Greater
                As2Value b = ToPrimitive(pop()), a = ToPrimitive(pop());
                if (op == 0x67) std::swap(a, b);
                if (a.type == As2Value::Type::String && b.type == As2Value::Type::String) {
                    st.push_back(As2Value::Bool(a.s < b.s));
                } else {
                    double x = ToNumber(a), y = ToNumber(b);
                    st.push_back(std::isnan(x) || std::isnan(y) ? As2Value{} : As2Value::Bool(x < y));
                }
                break;
            }
            case 0x49: { As2Value b = pop(), a = pop(); st.push_back(As2Value::Bool(Equals(a, b))); break; }
            case 0x4A: st.push_back(As2Value::Num(ToNumber(pop()))); break;
            case 0x4B: st.push_back(As2Value::Str(ToString(pop()))); break;
            case 0x4C: st.push_back(st.empty() ? As2Value{} : st.back()); break;
            case 0x4D: if (st.size() >= 2) std::swap(st[st.size() - 1], st[st.size() - 2]); break;
            case 0x4E: {  // GetMember
                As2Value name = pop(), obj = pop();
                st.push_back(Get(obj, ToString(name)));
                break;
            }
            case 0x4F: {  // SetMember
                As2Value v = pop(), name = pop(), obj = pop();
                Set(obj, ToString(name), v);
                break;
            }
            case 0x50: st.push_back(As2Value::Num(ToNumber(pop()) + 1)); break;
            case 0x51: st.push_back(As2Value::Num(ToNumber(pop()) - 1)); break;
            case 0x52: {  // CallMethod
                As2Value nameV = pop(), obj = pop();
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                std::vector<As2Value> a = popArgs(n);
                const std::string name = nameV.IsUndefined() ? "" : ToString(nameV);
                if (obj.IsObject() && obj.o->superProto) {  // super(...) or super.m(...)
                    As2Value fn = name.empty() ? As2Value::Obj(obj.o->superCtor) : Get(As2Value::Obj(obj.o->superProto), name);
                    if (fn.IsObject() && fn.o->function) {
                        As2Value home = As2Value::Obj(obj.o->superProto);
                        As2Value saved = fn.o->props.count("__home") ? fn.o->props["__home"] : As2Value{};
                        if (!name.empty()) fn.o->props["__home"] = home;
                        st.push_back(Call(fn, obj.o->superThis, a));
                        if (!name.empty()) {
                            if (saved.IsUndefined()) fn.o->props.erase("__home");
                            else fn.o->props["__home"] = saved;
                        }
                    } else {
                        st.push_back({});
                    }
                    break;
                }
                if (name.empty()) {
                    st.push_back(Call(obj, As2Value{}, a));
                    break;
                }
                // Find the owner prototype so super inside the method resolves from it.
                As2Value fn;
                As2Ref owner;
                if (obj.IsObject()) {
                    for (As2Object* p = obj.o.get(); p; p = p->proto.get()) {
                        auto it = p->props.find(name);
                        if (it != p->props.end()) {
                            fn = it->second;
                            if (p != obj.o.get()) {
                                // p is a prototype object: find its shared_ptr via its child's proto link
                                for (As2Object* q = obj.o.get(); q; q = q->proto.get())
                                    if (q->proto.get() == p) owner = q->proto;
                            }
                            break;
                        }
                    }
                }
                if (fn.IsUndefined()) fn = Get(obj, name);
                if (fn.IsObject() && fn.o->function && owner) {
                    As2Value saved = fn.o->props.count("__home") ? fn.o->props["__home"] : As2Value{};
                    fn.o->props["__home"] = As2Value::Obj(owner);
                    st.push_back(Call(fn, obj, a));
                    if (saved.IsUndefined()) fn.o->props.erase("__home");
                    else fn.o->props["__home"] = saved;
                } else {
                    st.push_back(Call(fn, obj, a));
                }
                break;
            }
            case 0x53: {  // NewMethod
                As2Value nameV = pop(), obj = pop();
                size_t n = size_t(std::max(0.0, ToNumber(pop())));
                std::vector<As2Value> a = popArgs(n);
                As2Value ctor = (nameV.IsUndefined() || ToString(nameV).empty()) ? obj : Get(obj, ToString(nameV));
                st.push_back(Construct(ctor, a));
                break;
            }
            case 0x54: {  // InstanceOf
                As2Value ctor = pop(), obj = pop();
                As2Value proto = Get(ctor, "prototype");
                bool ok = false;
                if (obj.IsObject() && proto.IsObject())
                    for (As2Object* p = obj.o->proto.get(); p && !ok; p = p->proto.get()) ok = p == proto.o.get();
                st.push_back(As2Value::Bool(ok));
                break;
            }
            // ECMA-262 ToInt32: NaN/Infinity -> 0, otherwise truncate and wrap modulo 2^32 (4294967295 -> -1).
            case 0x60: { int32_t b = ToInt32(ToNumber(pop())), a = ToInt32(ToNumber(pop())); st.push_back(As2Value::Num(a & b)); break; }
            case 0x61: { int32_t b = ToInt32(ToNumber(pop())), a = ToInt32(ToNumber(pop())); st.push_back(As2Value::Num(a | b)); break; }
            case 0x62: { int32_t b = ToInt32(ToNumber(pop())), a = ToInt32(ToNumber(pop())); st.push_back(As2Value::Num(a ^ b)); break; }
            case 0x63: { int32_t b = ToInt32(ToNumber(pop())), a = ToInt32(ToNumber(pop())); st.push_back(As2Value::Num(int32_t(uint32_t(a) << (b & 31)))); break; }
            case 0x64: { int32_t b = ToInt32(ToNumber(pop())), a = ToInt32(ToNumber(pop())); st.push_back(As2Value::Num(a >> (b & 31))); break; }
            case 0x65: { int32_t b = ToInt32(ToNumber(pop())); uint32_t a = uint32_t(ToInt32(ToNumber(pop()))); st.push_back(As2Value::Num(double(a >> (b & 31)))); break; }
            case 0x66: {  // StrictEquals
                As2Value b = pop(), a = pop();
                st.push_back(As2Value::Bool(a.type == b.type && Equals(a, b)));
                break;
            }
            case 0x68: { std::string b = ToString(pop()), a = ToString(pop()); st.push_back(As2Value::Bool(a > b)); break; }
            case 0x69: {  // Extends: sub, super
                As2Value sup = pop(), sub = pop();
                As2Ref proto = NewObject(Get(sup, "prototype").IsObject() ? Get(sup, "prototype").o : objectProto_);
                proto->props["__constructor__"] = sup;
                Set(sub, "prototype", As2Value::Obj(proto));
                break;
            }
            // ------------------------------------------------------------------ actions with data
            case 0x81: if (f.target) player_.GotoFrame(*f.target, u16(data), false); break;
            case 0x83: {  // GetURL: fscommand:<name> goes to the game
                size_t at = data;
                std::string url = cstr(at, next), target = cstr(at, next);
                if (url.rfind("FSCommand:", 0) == 0 && onExternal) onExternal(url.substr(10), {As2Value::Str(target)});
                break;
            }
            case 0x87: { uint8_t r = code[data]; if (r < f.regs.size()) f.regs[r] = st.empty() ? As2Value{} : st.back(); break; }
            case 0x88: {
                uint16_t n = u16(data);
                size_t at = data + 2;
                f.constants.clear();
                for (uint16_t i = 0; i < n; ++i) f.constants.push_back(cstr(at, next));
                break;
            }
            case 0x8A: break;
            case 0x8B: {  // SetTarget "path" ("" = back to the original)
                size_t at = data;
                std::string path = cstr(at, next);
                if (path.empty()) f.target = original;
                else {
                    SgfxInstance* t = TargetOf(f, As2Value::Str(path));
                    f.target = t ? t : original;
                }
                break;
            }
            case 0x8C: {
                size_t at = data;
                std::string label = cstr(at, next);
                if (f.target) player_.GotoLabel(*f.target, label, false);
                break;
            }
            case 0x8D: pop(); break;
            case 0x8E: case 0x9B: {  // DefineFunction2 / DefineFunction
                size_t at = data;
                auto fn = std::make_shared<As2Function>();
                std::string name = cstr(at, next);
                uint16_t nparams = u16(at);
                at += 2;
                if (op == 0x8E) {
                    fn->v2 = true;
                    fn->registers = code[at++];
                    fn->flags = u16(at);
                    at += 2;
                    for (uint16_t i = 0; i < nparams; ++i) {
                        int reg = code[at++];
                        fn->params.push_back({reg, cstr(at, next)});
                    }
                } else {
                    for (uint16_t i = 0; i < nparams; ++i) fn->params.push_back({0, cstr(at, next)});
                }
                uint16_t size = u16(at);
                if (next + size > end) throw std::runtime_error("function body past end");
                fn->code.assign(code.begin() + next, code.begin() + next + size);
                fn->scope = f.scope;
                if (f.locals) {
                    // locals already in f.scope (pushed by Call)
                } else if (f.target) {
                    fn->scope.push_back(ClipObject(*f.target));
                }
                fn->constants = f.constants;
                fn->target = f.target;
                As2Ref obj = NewObject(functionProto_);
                obj->function = fn;
                As2Ref proto = NewObject(objectProto_);
                proto->props["constructor"] = As2Value::Obj(obj);
                obj->props["prototype"] = As2Value::Obj(proto);
                if (name.empty()) st.push_back(As2Value::Obj(obj));
                else if (f.locals) f.locals->props[name] = As2Value::Obj(obj);
                else Assign(f, name, As2Value::Obj(obj));
                next += size;
                break;
            }
            case 0x8F: {  // Try
                size_t at = data;
                const uint8_t flags = code[at++];
                const uint16_t trySize = u16(at), catchSize = u16(at + 2), finallySize = u16(at + 4);
                at += 6;
                std::string catchName;
                int catchReg = -1;
                if (flags & 0x04) catchReg = code[at++];
                else catchName = cstr(at, next);
                const size_t tryStart = next, catchStart = tryStart + trySize, finallyStart = catchStart + catchSize;
                try {
                    Execute(code, tryStart, catchStart, f);
                } catch (const As2Throw& t) {
                    if (flags & 0x01) {
                        if (catchReg >= 0 && size_t(catchReg) < f.regs.size()) f.regs[catchReg] = t.value;
                        else if (f.locals) f.locals->props[catchName] = t.value;
                        else Assign(f, catchName, t.value);
                        Execute(code, catchStart, finallyStart, f);
                    } else if (!(flags & 0x02)) {
                        throw;
                    }
                }
                if ((flags & 0x02) && !f.returned) Execute(code, finallyStart, finallyStart + finallySize, f);
                next = finallyStart + finallySize;
                break;
            }
            case 0x94: {  // With
                const uint16_t size = u16(data);
                As2Value obj = pop();
                if (obj.IsObject()) {
                    f.scope.push_back(obj.o);
                    Execute(code, next, next + size, f);
                    f.scope.pop_back();
                }
                next += size;
                break;
            }
            case 0x96: {  // Push
                size_t at = data;
                while (at < next) {
                    const uint8_t type = code[at++];
                    switch (type) {
                        case 0: st.push_back(As2Value::Str(cstr(at, next))); break;
                        case 1: { float v; std::memcpy(&v, &code[at], 4); at += 4; st.push_back(As2Value::Num(v)); break; }
                        case 2: st.push_back(As2Value::Null()); break;
                        case 3: st.push_back({}); break;
                        case 4: { uint8_t r = code[at++]; st.push_back(r < f.regs.size() ? f.regs[r] : As2Value{}); break; }
                        case 5: st.push_back(As2Value::Bool(code[at++] != 0)); break;
                        case 6: {  // double with swapped 32-bit halves
                            uint8_t b[8];
                            std::memcpy(b, &code[at + 4], 4);
                            std::memcpy(b + 4, &code[at], 4);
                            double v;
                            std::memcpy(&v, b, 8);
                            at += 8;
                            st.push_back(As2Value::Num(v));
                            break;
                        }
                        case 7: { int32_t v; std::memcpy(&v, &code[at], 4); at += 4; st.push_back(As2Value::Num(v)); break; }
                        case 8: { uint8_t i = code[at++]; st.push_back(i < f.constants.size() ? As2Value::Str(f.constants[i]) : As2Value{}); break; }
                        case 9: { uint16_t i = u16(at); at += 2; st.push_back(i < f.constants.size() ? As2Value::Str(f.constants[i]) : As2Value{}); break; }
                        default: at = next; break;
                    }
                }
                break;
            }
            case 0x99: next = size_t(int64_t(next) + int16_t(u16(data))); break;
            case 0x9A: {  // GetURL2
                As2Value target = pop(), url = pop();
                std::string u = ToString(url);
                if (u.rfind("FSCommand:", 0) == 0 && onExternal) onExternal(u.substr(10), {target});
                break;
            }
            case 0x9D: if (ToBool(pop())) next = size_t(int64_t(next) + int16_t(u16(data))); break;
            case 0x9E: {  // Call frame
                As2Value fr = pop();
                SgfxInstance* t = f.target;
                if (t && t->sprite) {
                    int index = -1;
                    if (fr.type == As2Value::Type::String) {
                        auto it = t->sprite->labels.find(fr.s);
                        if (it != t->sprite->labels.end()) index = it->second;
                    } else {
                        index = int(ToNumber(fr)) - 1;
                    }
                    if (index >= 0 && index < int(t->sprite->frames.size()))
                        for (const Bytes& a : t->sprite->frames[index].actions) RunActions(*t, a);
                }
                break;
            }
            case 0x9F: {  // GotoFrame2
                const uint8_t flags = code[data];
                int bias = (flags & 0x02) ? u16(data + 1) : 0;
                As2Value fr = pop();
                SgfxInstance* t = f.target;
                if (fr.type == As2Value::Type::String && !fr.s.empty() && !std::isdigit(static_cast<unsigned char>(fr.s[0]))) {
                    std::string s = fr.s;
                    const size_t colon = s.rfind(':');
                    if (colon != std::string::npos) {
                        t = TargetOf(f, As2Value::Str(s.substr(0, colon)));
                        s = s.substr(colon + 1);
                    }
                    if (t) player_.GotoLabel(*t, s, flags & 1);
                } else if (t) {
                    player_.GotoFrame(*t, int(ToNumber(fr)) - 1 + bias, flags & 1);
                }
                break;
            }
            default: break;  // unknown/unsupported: skipped
        }
        pc = next;
    }
    if (f.returned) return f.result;
    (void)clipOf;
    return {};
}

std::vector<std::string> As2Vm::FunctionNames(const As2Value& obj) {
    std::vector<std::string> out;
    if (!obj.IsObject()) return out;
    for (const auto& [k, v] : obj.o->props)
        if (v.IsObject() && v.o->function) out.push_back(k);
    return out;
}

void As2Vm::Tick(float dt) {
    FlushLoads();
    time_ += dt;
    // onEnterFrame on every clip that has one (parents first).
    std::vector<SgfxInstance*> order;
    std::function<void(SgfxInstance&)> walk = [&](SgfxInstance& c) {
        order.push_back(&c);
        for (auto& [d, ch] : c.children) walk(*ch);
    };
    walk(player_.Root());
    std::vector<As2Ref> objs;
    for (SgfxInstance* c : order)
        if (c->script) objs.push_back(ClipObject(*c));
    for (auto& o : objs) {
        if (!o->clip) continue;
        auto it = o->props.find("onEnterFrame");
        if (it == o->props.end() || !it->second.IsObject()) continue;
        instructions = 0;
        try {
            Call(it->second, As2Value::Obj(o), {});
        } catch (...) {
            ++errors;
        }
    }
    for (size_t i = 0; i < intervals_.size(); ++i) {
        if (time_ < intervals_[i].next) continue;
        Interval iv = intervals_[i];
        intervals_[i].next = time_ + std::max(0.001f, iv.period);
        instructions = 0;
        try {
            if (!iv.method.empty()) CallMethod(iv.self, iv.method, iv.args);
            else Call(iv.fn, As2Value{}, iv.args);
        } catch (...) {
            ++errors;
        }
        if (iv.id < 0) {  // setTimeout: once
            intervals_.erase(intervals_.begin() + long(i));
            --i;
        }
    }
    TickTweens(dt);
}

// GFx tweens: value = ease(t, from, to - from, duration) (mx.transitions signature) or linear without an easing
// function; at the end the target values are set and onTweenComplete runs on the clip.
As2Vm::Tween* As2Vm::FindTween(uint64_t id) {
    for (Tween& tw : tweens_)
        if (tw.id == id) return &tw;
    return nullptr;
}

// Movie code runs inside a tick (ease functions, property setters, onTweenComplete) and may start, replace or end
// tweens: that reallocates tweens_ and edits a running tween's props. So nothing here keeps a reference or iterator
// across such a call; tweens are found again by id (it used to hold Tween& / a props iterator: use-after-free,
// seen as random access violations on the result screen).
void As2Vm::TickTweens(float dt) {
    std::vector<uint64_t> ids;
    for (const Tween& tw : tweens_) ids.push_back(tw.id);  // tweens started during this tick run from the next one
    std::vector<As2Ref> done;
    for (const uint64_t id : ids) {
        Tween* tw = FindTween(id);
        if (!tw) continue;  // ended by movie code earlier in this tick
        if (!tw->clip || !tw->clip->clip) {  // the clip was removed
            tweens_.erase(tweens_.begin() + (tw - tweens_.data()));
            continue;
        }
        tw->elapsed = std::min(tw->duration, tw->elapsed + dt);
        const As2Ref clip = tw->clip;
        const float elapsed = tw->elapsed, duration = tw->duration;
        const As2Value ease = tw->ease;
        const auto props = tw->props;  // copy: a newer tween may take properties over meanwhile
        for (const auto& [name, from, to] : props) {
            if (Tween* cur = FindTween(id); !cur || std::none_of(cur->props.begin(), cur->props.end(), [&](const auto& p) {
                    return std::get<0>(p) == name;
                }))
                continue;  // ended, or this property now belongs to a newer tween
            double v = to;
            if (elapsed < duration && duration > 0) {
                v = from + (to - from) * (elapsed / duration);
                if (ease.IsObject()) {
                    instructions = 0;
                    try {
                        v = ToNumber(Call(ease, As2Value{}, {As2Value::Num(elapsed), As2Value::Num(from),
                                                            As2Value::Num(to - from), As2Value::Num(duration)}));
                    } catch (...) {
                        ++errors;
                    }
                }
            }
            Set(As2Value::Obj(clip), name, As2Value::Num(v));
        }
        if (Tween* cur = FindTween(id); cur && cur->elapsed >= cur->duration) {
            tweens_.erase(tweens_.begin() + (cur - tweens_.data()));
            done.push_back(clip);
        }
    }
    for (const As2Ref& clip : done) {  // callbacks may start new tweens
        if (!clip || !clip->clip) continue;
        const As2Value self = As2Value::Obj(clip);
        const As2Value fn = Get(self, "onTweenComplete");
        if (!fn.IsObject()) continue;
        instructions = 0;
        try {
            Call(fn, self, {});
        } catch (...) {
            ++errors;
        }
    }
}

// ---------------------------------------------------------------------------------------------- natives

void As2Vm::InstallNatives() {
    auto def = [&](As2Ref on, const std::string& name, As2Native fn) { on->props[name] = As2Value::Obj(NewNative(std::move(fn))); };
    auto arg = [](const std::vector<As2Value>& a, size_t i) { return i < a.size() ? a[i] : As2Value{}; };
    auto G = global_;
    auto ctorWith = [&](As2Ref proto, As2Native fn) {
        As2Ref c = NewNative(std::move(fn));
        c->props["prototype"] = As2Value::Obj(proto);
        proto->props["constructor"] = As2Value::Obj(c);
        return c;
    };

    // Object
    As2Ref objectCtor = ctorWith(objectProto_, [](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return a.empty() || !a[0].IsObject() ? self : a[0];
    });
    G->props["Object"] = As2Value::Obj(objectCtor);
    def(objectCtor, "registerClass", [this, arg](As2Vm&, const As2Value&, const std::vector<As2Value>& a) {
        const std::string name = ToString(arg(a, 0));
        // The name is an export of the movie whose code runs (an imported movie's names map to its copied ids).
        const auto& names = initExports_ ? *initExports_ : player_.movie().exports;
        if (auto it = names.find(name); it != names.end()) registryById_[it->second] = arg(a, 1);
        if (!initExports_) registry_[name] = arg(a, 1);
        return As2Value::Bool(true);
    });
    def(objectProto_, "addProperty", [arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return As2Value::Bool(false);
        // Flash (Object.addProperty): no property is created - false - when the name is empty, the getter is not a
        // function, or the setter is neither a function nor null (null = read-only). A subclass that defines only
        // one accessor half (Item_Equipment's Gemini Slot: selected) must not shadow its base class's accessor.
        const As2Value name = arg(a, 0), getter = arg(a, 1), setter = arg(a, 2);
        const bool setterOk = setter.IsObject() || setter.type == As2Value::Type::Null;
        if (const char* w = std::getenv("HW_AS2_ACCESSOR"); w && name.s == w)  // research: who registers an accessor
            std::printf("as2 addProperty %s on %p: getter %s, setter %s\n", w, static_cast<void*>(self.o.get()),
                        getter.IsObject() ? "function" : "missing", setter.IsObject() ? "function" : "missing");
        if (name.s.empty() || !getter.IsObject() || !setterOk) return As2Value::Bool(false);
        self.o->accessors[name.s] = {getter, setter.IsObject() ? setter : As2Value{}};
        return As2Value::Bool(true);
    });
    def(objectProto_, "hasOwnProperty", [arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        return As2Value::Bool(self.IsObject() && (self.o->props.count(vm.ToString(arg(a, 0))) ||
                                                 self.o->accessors.count(vm.ToString(arg(a, 0)))));
    });
    def(objectProto_, "toString", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) {
        if (self.IsObject() && !self.o->isArray && !self.o->clip && !self.o->function) return As2Value::Str("[object Object]");
        return As2Value::Str(vm.ToString(self));
    });
    def(objectProto_, "valueOf", [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; });
    def(objectProto_, "watch", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(false); });
    def(objectProto_, "unwatch", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(false); });
    def(objectProto_, "isPropertyEnumerable", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(true); });
    def(objectProto_, "isPrototypeOf", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(false); });

    // Function
    As2Ref functionCtor = ctorWith(functionProto_, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; });
    G->props["Function"] = As2Value::Obj(functionCtor);
    def(functionProto_, "call", [arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::vector<As2Value> rest(a.size() > 1 ? a.begin() + 1 : a.end(), a.end());
        return vm.Call(self, arg(a, 0), rest);
    });
    def(functionProto_, "apply", [arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::vector<As2Value> args;
        As2Value list = arg(a, 1);
        if (list.IsObject() && list.o->isArray) args = list.o->array;
        return vm.Call(self, arg(a, 0), args);
    });

    // Array
    As2Ref arrayCtor = ctorWith(arrayProto_, [this](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        As2Ref arr = self.IsObject() ? self.o : NewArray();
        arr->isArray = true;
        arr->proto = arrayProto_;
        if (a.size() == 1 && a[0].type == As2Value::Type::Number) arr->array.resize(size_t(std::max(0.0, a[0].n)));
        else arr->array = a;
        (void)vm;
        return As2Value::Obj(arr);
    });
    G->props["Array"] = As2Value::Obj(arrayCtor);
    auto arr = [](const As2Value& v) -> std::vector<As2Value>* { return v.IsObject() && v.o->isArray ? &v.o->array : nullptr; };
    def(arrayProto_, "push", [arr](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return As2Value{};
        v->insert(v->end(), a.begin(), a.end());
        return As2Value::Num(double(v->size()));
    });
    def(arrayProto_, "pop", [arr](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        auto* v = arr(self);
        if (!v || v->empty()) return As2Value{};
        As2Value x = v->back();
        v->pop_back();
        return x;
    });
    def(arrayProto_, "shift", [arr](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        auto* v = arr(self);
        if (!v || v->empty()) return As2Value{};
        As2Value x = v->front();
        v->erase(v->begin());
        return x;
    });
    def(arrayProto_, "unshift", [arr](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return As2Value{};
        v->insert(v->begin(), a.begin(), a.end());
        return As2Value::Num(double(v->size()));
    });
    def(arrayProto_, "join", [arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return As2Value::Str("");
        std::string sep = a.empty() || a[0].IsUndefined() ? "," : vm.ToString(a[0]), s;
        for (size_t i = 0; i < v->size(); ++i) s += (i ? sep : "") + ((*v)[i].IsUndefined() ? std::string() : vm.ToString((*v)[i]));
        return As2Value::Str(s);
    });
    def(arrayProto_, "toString", [arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) { return As2Value::Str(vm.ToString(self)); });
    def(arrayProto_, "slice", [this, arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return As2Value::Obj(NewArray());
        long n = long(v->size());
        long s = a.size() > 0 ? long(vm.ToNumber(a[0])) : 0, e = a.size() > 1 ? long(vm.ToNumber(a[1])) : n;
        if (s < 0) s += n;
        if (e < 0) e += n;
        s = std::clamp(s, 0L, n), e = std::clamp(e, 0L, n);
        return As2Value::Obj(NewArray(e > s ? std::vector<As2Value>(v->begin() + s, v->begin() + e) : std::vector<As2Value>{}));
    });
    def(arrayProto_, "splice", [this, arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return As2Value::Obj(NewArray());
        long n = long(v->size());
        long s = a.size() > 0 ? long(vm.ToNumber(a[0])) : 0;
        if (s < 0) s += n;
        s = std::clamp(s, 0L, n);
        long c = a.size() > 1 ? std::clamp(long(vm.ToNumber(a[1])), 0L, n - s) : n - s;
        std::vector<As2Value> removed(v->begin() + s, v->begin() + s + c);
        v->erase(v->begin() + s, v->begin() + s + c);
        if (a.size() > 2) v->insert(v->begin() + s, a.begin() + 2, a.end());
        return As2Value::Obj(NewArray(removed));
    });
    def(arrayProto_, "concat", [this, arr](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        std::vector<As2Value> out;
        if (auto* v = arr(self)) out = *v;
        for (const auto& x : a) {
            if (auto* w = arr(x)) out.insert(out.end(), w->begin(), w->end());
            else out.push_back(x);
        }
        return As2Value::Obj(NewArray(out));
    });
    def(arrayProto_, "reverse", [arr](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (auto* v = arr(self)) std::reverse(v->begin(), v->end());
        return self;
    });
    def(arrayProto_, "sort", [arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v) return self;
        if (!a.empty() && a[0].IsObject() && a[0].o->function) {
            As2Value cmp = a[0];
            std::stable_sort(v->begin(), v->end(), [&](const As2Value& x, const As2Value& y) {
                return vm.ToNumber(vm.Call(cmp, As2Value{}, {x, y})) < 0;
            });
        } else {
            const bool numeric = !a.empty() && (int(vm.ToNumber(a[0])) & 16);
            std::stable_sort(v->begin(), v->end(), [&](const As2Value& x, const As2Value& y) {
                return numeric ? vm.ToNumber(x) < vm.ToNumber(y) : vm.ToString(x) < vm.ToString(y);
            });
        }
        return self;
    });
    def(arrayProto_, "sortOn", [arr](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        auto* v = arr(self);
        if (!v || a.empty()) return self;
        std::string field = vm.ToString(a[0]);
        const bool numeric = a.size() > 1 && (int(vm.ToNumber(a[1])) & 16);
        std::stable_sort(v->begin(), v->end(), [&](const As2Value& x, const As2Value& y) {
            As2Value fx = vm.Get(x, field), fy = vm.Get(y, field);
            return numeric ? vm.ToNumber(fx) < vm.ToNumber(fy) : vm.ToString(fx) < vm.ToString(fy);
        });
        return self;
    });

    // String
    As2Ref stringCtor = ctorWith(stringProto_, [this](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::string s = a.empty() ? "" : vm.ToString(a[0]);
        if (self.IsObject() && !self.o->clip) self.o->props["__value"] = As2Value::Str(s);
        return As2Value::Str(s);
    });
    G->props["String"] = As2Value::Obj(stringCtor);
    auto str = [](As2Vm& vm, const As2Value& self) { return Widen(vm.ToString(self)); };
    def(stringCtor, "fromCharCode", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        std::wstring w;
        for (const auto& x : a) w += wchar_t(vm.ToNumber(x));
        return As2Value::Str(Narrow(w));
    });
    def(stringProto_, "charAt", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        size_t i = a.empty() ? 0 : size_t(std::max(0.0, vm.ToNumber(a[0])));
        return As2Value::Str(i < s.size() ? Narrow(s.substr(i, 1)) : "");
    });
    def(stringProto_, "charCodeAt", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        size_t i = a.empty() ? 0 : size_t(std::max(0.0, vm.ToNumber(a[0])));
        return i < s.size() ? As2Value::Num(s[i]) : As2Value::Num(kNaN);
    });
    def(stringProto_, "indexOf", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self), n = a.empty() ? L"" : Widen(vm.ToString(a[0]));
        size_t from = a.size() > 1 ? size_t(std::max(0.0, vm.ToNumber(a[1]))) : 0;
        size_t r = s.find(n, from);
        return As2Value::Num(r == std::wstring::npos ? -1 : double(r));
    });
    def(stringProto_, "lastIndexOf", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self), n = a.empty() ? L"" : Widen(vm.ToString(a[0]));
        size_t r = s.rfind(n);
        return As2Value::Num(r == std::wstring::npos ? -1 : double(r));
    });
    def(stringProto_, "substr", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        long n = long(s.size());
        long st = a.empty() ? 0 : long(vm.ToNumber(a[0]));
        if (st < 0) st = std::max(0L, n + st);
        long len = a.size() > 1 && !a[1].IsUndefined() ? long(vm.ToNumber(a[1])) : n - st;
        if (st >= n || len <= 0) return As2Value::Str("");
        return As2Value::Str(Narrow(s.substr(size_t(st), size_t(len))));
    });
    def(stringProto_, "substring", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        long n = long(s.size());
        long x = a.empty() ? 0 : std::clamp(long(vm.ToNumber(a[0])), 0L, n);
        long y = a.size() > 1 && !a[1].IsUndefined() ? std::clamp(long(vm.ToNumber(a[1])), 0L, n) : n;
        if (x > y) std::swap(x, y);
        return As2Value::Str(Narrow(s.substr(size_t(x), size_t(y - x))));
    });
    def(stringProto_, "slice", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        long n = long(s.size());
        long x = a.empty() ? 0 : long(vm.ToNumber(a[0])), y = a.size() > 1 && !a[1].IsUndefined() ? long(vm.ToNumber(a[1])) : n;
        if (x < 0) x += n;
        if (y < 0) y += n;
        x = std::clamp(x, 0L, n), y = std::clamp(y, 0L, n);
        return As2Value::Str(y > x ? Narrow(s.substr(size_t(x), size_t(y - x))) : "");
    });
    def(stringProto_, "split", [this, str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::wstring s = str(vm, self);
        std::vector<As2Value> parts;
        if (a.empty() || a[0].IsUndefined()) {
            parts.push_back(As2Value::Str(Narrow(s)));
        } else {
            std::wstring d = Widen(vm.ToString(a[0]));
            if (d.empty()) {
                for (wchar_t c : s) parts.push_back(As2Value::Str(Narrow(std::wstring(1, c))));
            } else {
                size_t p = 0;
                for (size_t q; (q = s.find(d, p)) != std::wstring::npos; p = q + d.size()) parts.push_back(As2Value::Str(Narrow(s.substr(p, q - p))));
                parts.push_back(As2Value::Str(Narrow(s.substr(p))));
            }
        }
        return As2Value::Obj(NewArray(parts));
    });
    def(stringProto_, "toUpperCase", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) {
        std::wstring s = str(vm, self);
        for (auto& c : s) c = wchar_t(towupper(c));
        return As2Value::Str(Narrow(s));
    });
    def(stringProto_, "toLowerCase", [str](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) {
        std::wstring s = str(vm, self);
        for (auto& c : s) c = wchar_t(towlower(c));
        return As2Value::Str(Narrow(s));
    });
    def(stringProto_, "concat", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        std::string s = vm.ToString(self);
        for (const auto& x : a) s += vm.ToString(x);
        return As2Value::Str(s);
    });
    def(stringProto_, "toString", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) { return As2Value::Str(vm.ToString(self)); });

    // Number, Boolean, globals
    As2Ref numberProto = NewObject(objectProto_);
    As2Ref numberCtor = ctorWith(numberProto, [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return As2Value::Num(a.empty() ? 0 : vm.ToNumber(a[0]));
    });
    numberCtor->props["MAX_VALUE"] = As2Value::Num(std::numeric_limits<double>::max());
    numberCtor->props["MIN_VALUE"] = As2Value::Num(std::numeric_limits<double>::denorm_min());
    numberCtor->props["NaN"] = As2Value::Num(kNaN);
    numberCtor->props["POSITIVE_INFINITY"] = As2Value::Num(std::numeric_limits<double>::infinity());
    numberCtor->props["NEGATIVE_INFINITY"] = As2Value::Num(-std::numeric_limits<double>::infinity());
    G->props["Number"] = As2Value::Obj(numberCtor);
    As2Ref boolProto = NewObject(objectProto_);
    G->props["Boolean"] = As2Value::Obj(ctorWith(boolProto, [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return As2Value::Bool(!a.empty() && vm.ToBool(a[0]));
    }));
    def(G, "parseInt", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        std::string s = a.empty() ? "" : vm.ToString(a[0]);
        int radix = a.size() > 1 ? int(vm.ToNumber(a[1])) : 10;
        try {
            size_t used = 0;
            long long v = std::stoll(s, &used, radix ? radix : 10);
            return As2Value::Num(double(v));
        } catch (...) {
            return As2Value::Num(kNaN);
        }
    });
    def(G, "parseFloat", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        try {
            return As2Value::Num(std::stod(a.empty() ? "" : vm.ToString(a[0])));
        } catch (...) {
            return As2Value::Num(kNaN);
        }
    });
    def(G, "isNaN", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) { return As2Value::Bool(std::isnan(a.empty() ? kNaN : vm.ToNumber(a[0]))); });
    def(G, "isFinite", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) { return As2Value::Bool(std::isfinite(a.empty() ? kNaN : vm.ToNumber(a[0]))); });
    def(G, "escape", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) { return As2Value::Str(a.empty() ? "" : vm.ToString(a[0])); });
    def(G, "unescape", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) { return As2Value::Str(a.empty() ? "" : vm.ToString(a[0])); });
    def(G, "ASSetPropFlags", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; });
    def(G, "trace", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        if (vm.onTrace && !a.empty()) vm.onTrace(vm.ToString(a[0]));
        return As2Value{};
    });
    def(G, "getTimer", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(double(time_ * 1000)); });
    auto addInterval = [this](const std::vector<As2Value>& a, bool once) {
        Interval iv;
        iv.id = once ? -nextInterval_ : nextInterval_;
        size_t at = 0;
        if (a.size() >= 2 && a[0].IsObject() && !a[0].o->function && a[1].type == As2Value::Type::String) {
            iv.self = a[0];
            iv.method = a[1].s;
            at = 2;
        } else {
            iv.fn = a.empty() ? As2Value{} : a[0];
            at = 1;
        }
        iv.period = at < a.size() ? float(ToNumber(a[at])) / 1000.0f : 0.0f;
        iv.args.assign(a.size() > at + 1 ? a.begin() + long(at) + 1 : a.end(), a.end());
        iv.next = time_ + std::max(0.001f, iv.period);
        intervals_.push_back(iv);
        return As2Value::Num(nextInterval_++);
    };
    def(G, "setInterval", [addInterval](As2Vm&, const As2Value&, const std::vector<As2Value>& a) { return addInterval(a, false); });
    def(G, "setTimeout", [addInterval](As2Vm&, const As2Value&, const std::vector<As2Value>& a) { return addInterval(a, true); });
    auto clearIv = [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        int id = a.empty() ? 0 : int(vm.ToNumber(a[0]));
        std::erase_if(intervals_, [id](const Interval& iv) { return iv.id == id || iv.id == -id; });
        return As2Value{};
    };
    def(G, "clearInterval", clearIv);
    def(G, "clearTimeout", clearIv);

    // Math
    As2Ref math = NewObject();
    G->props["Math"] = As2Value::Obj(math);
    auto m1 = [&](const char* n, double (*fn)(double)) {
        def(math, n, [fn](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) { return As2Value::Num(fn(a.empty() ? kNaN : vm.ToNumber(a[0]))); });
    };
    m1("abs", [](double x) { return std::fabs(x); });
    m1("ceil", [](double x) { return std::ceil(x); });
    m1("floor", [](double x) { return std::floor(x); });
    m1("round", [](double x) { return std::floor(x + 0.5); });
    m1("sqrt", [](double x) { return std::sqrt(x); });
    m1("sin", [](double x) { return std::sin(x); });
    m1("cos", [](double x) { return std::cos(x); });
    m1("tan", [](double x) { return std::tan(x); });
    m1("atan", [](double x) { return std::atan(x); });
    m1("asin", [](double x) { return std::asin(x); });
    m1("acos", [](double x) { return std::acos(x); });
    m1("exp", [](double x) { return std::exp(x); });
    m1("log", [](double x) { return std::log(x); });
    def(math, "atan2", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return As2Value::Num(a.size() < 2 ? kNaN : std::atan2(vm.ToNumber(a[0]), vm.ToNumber(a[1])));
    });
    def(math, "pow", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return As2Value::Num(a.size() < 2 ? kNaN : std::pow(vm.ToNumber(a[0]), vm.ToNumber(a[1])));
    });
    def(math, "max", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        double r = -std::numeric_limits<double>::infinity();
        for (const auto& x : a) r = std::max(r, vm.ToNumber(x));
        return As2Value::Num(r);
    });
    def(math, "min", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        double r = std::numeric_limits<double>::infinity();
        for (const auto& x : a) r = std::min(r, vm.ToNumber(x));
        return As2Value::Num(r);
    });
    def(math, "random", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(std::rand() / (RAND_MAX + 1.0)); });
    math->props["PI"] = As2Value::Num(3.14159265358979323846);
    math->props["E"] = As2Value::Num(2.718281828459045);
    math->props["SQRT2"] = As2Value::Num(1.4142135623730951);
    math->props["LN2"] = As2Value::Num(0.6931471805599453);
    math->props["LN10"] = As2Value::Num(2.302585092994046);

    // Environment objects the movies probe
    auto noop = [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; };
    // Key: real listeners and state, fed by KeyEvent (the host's keyboard and gamepad).
    As2Ref key = NewObject();
    def(key, "isDown", [this, arg](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        auto it = keysDown_.find(int(vm.ToNumber(arg(a, 0))));
        return As2Value::Bool(it != keysDown_.end() && it->second);
    });
    def(key, "getCode", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(lastKey_); });
    def(key, "getAscii", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        const int c = lastKey_;
        return As2Value::Num(c == 13 || c == 27 || c == 32 || c == 8 || c == 9 || (c >= '0' && c <= '9') ? c
                             : c >= 'A' && c <= 'Z' ? c + 32 : 0);
    });
    def(key, "isToggled", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(false); });
    auto addTo = [arg](std::vector<As2Value>& list) {
        return [&list, arg](As2Vm&, const As2Value&, const std::vector<As2Value>& a) {
            const As2Value o = arg(a, 0);
            if (!o.IsObject()) return As2Value::Bool(false);
            for (const auto& l : list)
                if (l.o == o.o) return As2Value::Bool(true);
            list.push_back(o);
            return As2Value::Bool(true);
        };
    };
    auto removeFrom = [arg](std::vector<As2Value>& list) {
        return [&list, arg](As2Vm&, const As2Value&, const std::vector<As2Value>& a) {
            const As2Value o = arg(a, 0);
            for (size_t i = 0; i < list.size(); ++i)
                if (o.IsObject() && list[i].o == o.o) {
                    list.erase(list.begin() + std::ptrdiff_t(i));
                    return As2Value::Bool(true);
                }
            return As2Value::Bool(false);
        };
    };
    def(key, "addListener", addTo(keyListeners_));
    def(key, "removeListener", removeFrom(keyListeners_));
    const std::pair<const char*, int> keyCodes[] = {{"BACKSPACE", 8}, {"TAB", 9},      {"ENTER", 13},  {"SHIFT", 16},
                                                    {"CONTROL", 17},  {"CAPSLOCK", 20}, {"ESCAPE", 27}, {"SPACE", 32},
                                                    {"PGUP", 33},     {"PGDN", 34},     {"END", 35},    {"HOME", 36},
                                                    {"LEFT", 37},     {"UP", 38},       {"RIGHT", 39},  {"DOWN", 40},
                                                    {"INSERT", 45},   {"DELETEKEY", 46}};
    for (const auto& [n, c] : keyCodes) key->props[n] = As2Value::Num(c);
    G->props["Key"] = As2Value::Obj(key);
    As2Ref mouse = NewObject();
    def(mouse, "addListener", noop);
    def(mouse, "removeListener", noop);
    def(mouse, "hide", noop);
    def(mouse, "show", noop);
    G->props["Mouse"] = As2Value::Obj(mouse);
    As2Ref stage = NewObject();
    stage->props["width"] = As2Value::Num((player_.movie().stage.xmax - player_.movie().stage.xmin) / 20);
    stage->props["height"] = As2Value::Num((player_.movie().stage.ymax - player_.movie().stage.ymin) / 20);
    stage->props["scaleMode"] = As2Value::Str("noScale");
    stage->props["align"] = As2Value::Str("TL");
    def(stage, "addListener", noop);
    def(stage, "removeListener", noop);
    G->props["Stage"] = As2Value::Obj(stage);
    // Selection with the Scaleform extensions CLIK's FocusHandler uses (per-controller focus, focus groups, findFocus).
    auto clipFromValue = [this](const As2Value& v) -> SgfxInstance* {
        if (v.IsObject()) return v.o->clip;
        if (v.type != As2Value::Type::String || v.s.empty()) return nullptr;
        std::string p = v.s;
        std::replace(p.begin(), p.end(), '/', '.');
        for (const char* pre : {"_level0.", "_root.", "."})
            if (p.rfind(pre, 0) == 0) p = p.substr(std::strlen(pre));
        if (p == "_level0" || p == "_root") return &player_.Root();
        return player_.Find(p);
    };
    As2Ref selection = NewObject();
    def(selection, "setFocus", [this, arg, clipFromValue](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        SetFocus(clipFromValue(arg(a, 0)), int(vm.ToNumber(arg(a, 1))));
        return As2Value::Bool(true);
    });
    def(selection, "getFocus", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        SgfxInstance* f = Focus();
        if (!f) return As2Value::Null();
        const std::string p = f->Path();
        return As2Value::Str(p.empty() ? "_level0" : "_level0." + p);
    });
    def(selection, "getControllerFocusGroup", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(0); });
    def(selection, "getControllerMaskByFocusGroup", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return As2Value::Num(double(0xFFFFFFFFu));  // one group holding every controller (Scaleform default)
    });
    def(selection, "findFocus", [this, arg, clipFromValue](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        SgfxInstance* f = FindFocus(vm.ToString(arg(a, 0)), clipFromValue(arg(a, 1)), vm.ToBool(arg(a, 2)),
                                    int(vm.ToNumber(arg(a, 5))));
        return f ? As2Value::Obj(ClipObject(*f)) : As2Value::Null();
    });
    def(selection, "moveFocus", [this, arg, clipFromValue](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        SgfxInstance* f = FindFocus(vm.ToString(arg(a, 0)), nullptr, vm.ToBool(arg(a, 2)), int(vm.ToNumber(arg(a, 3))));
        if (f) SetFocus(f, int(vm.ToNumber(arg(a, 3))));
        (void)clipFromValue;
        return f ? As2Value::Obj(ClipObject(*f)) : As2Value::Null();
    });
    for (const char* n : {"getCaretIndex", "getBeginIndex", "getEndIndex"})
        def(selection, n, [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(-1); });
    def(selection, "setSelection", noop);
    def(selection, "addListener", addTo(selectionListeners_));
    def(selection, "removeListener", removeFrom(selectionListeners_));
    // Scaleform: one focus group, one controller (the host feeds controller 0). Component focus setters loop over
    // Selection.numFocusGroups x System.capabilities.numControllers before calling Selection.setFocus.
    selection->props["numFocusGroups"] = As2Value::Num(1);
    G->props["Selection"] = As2Value::Obj(selection);
    G->props["gfxExtensions"] = As2Value::Bool(true);
    As2Ref system = NewObject();
    As2Ref capabilities = NewObject();
    capabilities->props["numControllers"] = As2Value::Num(1);
    system->props["capabilities"] = As2Value::Obj(capabilities);
    G->props["System"] = As2Value::Obj(system);
    As2Ref ei = NewObject();
    def(ei, "call", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        if (!onExternal || a.empty()) return As2Value{};
        std::vector<As2Value> rest(a.begin() + 1, a.end());
        return onExternal(vm.ToString(a[0]), rest);
    });
    def(ei, "addCallback", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        if (a.size() >= 3) global_->props["__callback_" + vm.ToString(a[0])] = As2Value::Obj(NewArray({a[1], a[2]}));
        return As2Value::Bool(true);
    });
    ei->props["available"] = As2Value::Bool(true);
    As2Ref flash = NewObject(), external = NewObject();
    external->props["ExternalInterface"] = As2Value::Obj(ei);
    flash->props["external"] = As2Value::Obj(external);
    G->props["flash"] = As2Value::Obj(flash);
    G->props["ExternalInterface"] = As2Value::Obj(ei);
    // flash.geom.Rectangle / Point: plain data with the members the movies use (the key-help layout keeps its
    // defaultRect_ and unions the button rectangles; without it every key-help list was right-aligned at x = 0).
    As2Ref geom = NewObject(), rectProto = NewObject(objectProto_), pointProto = NewObject(objectProto_);
    auto num = [this](const As2Value& o, const char* k) { return ToNumber(Get(o, k)); };
    auto makeRect = [this, rectProto](double x, double y, double w, double h) {
        As2Ref r = NewObject(rectProto);
        r->props["x"] = As2Value::Num(x), r->props["y"] = As2Value::Num(y);
        r->props["width"] = As2Value::Num(w), r->props["height"] = As2Value::Num(h);
        return As2Value::Obj(r);
    };
    geom->props["Rectangle"] = As2Value::Obj(ctorWith(rectProto, [arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return self;
        const char* keys[] = {"x", "y", "width", "height"};
        for (size_t i = 0; i < 4; ++i) {
            const As2Value v = arg(a, i);
            self.o->props[keys[i]] = As2Value::Num(v.IsUndefined() ? 0 : vm.ToNumber(v));
        }
        return self;
    }));
    def(rectProto, "clone", [num, makeRect](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        return makeRect(num(self, "x"), num(self, "y"), num(self, "width"), num(self, "height"));
    });
    def(rectProto, "isEmpty", [num](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        return As2Value::Bool(!(num(self, "width") > 0) || !(num(self, "height") > 0));
    });
    def(rectProto, "union", [num, makeRect, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        const As2Value o = arg(a, 0);
        const double ax = num(self, "x"), ay = num(self, "y"), aw = num(self, "width"), ah = num(self, "height");
        const double bx = num(o, "x"), by = num(o, "y"), bw = num(o, "width"), bh = num(o, "height");
        if (!(aw > 0) || !(ah > 0)) return makeRect(bx, by, bw, bh);  // Flash: an empty rectangle adds nothing
        if (!(bw > 0) || !(bh > 0)) return makeRect(ax, ay, aw, ah);
        const double x0 = std::min(ax, bx), y0 = std::min(ay, by);
        return makeRect(x0, y0, std::max(ax + aw, bx + bw) - x0, std::max(ay + ah, by + bh) - y0);
    });
    // top / left / bottom / right accessors (Flash: setting top or left keeps the opposite edge; bottom / right
    // resize). The inventory grid reads dispIndexRect.top / left to index its rows and columns.
    auto edge = [&](const char* name, bool vertical, bool start) {
        As2Ref getter = NewNative([num, vertical, start](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
            const double p = num(self, vertical ? "y" : "x"), s = num(self, vertical ? "height" : "width");
            return As2Value::Num(start ? p : p + s);
        });
        As2Ref setter = NewNative([num, vertical, start](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
            if (!self.IsObject() || a.empty()) return As2Value{};
            const double v = vm.ToNumber(a[0]);
            const char* pos = vertical ? "y" : "x";
            const char* size = vertical ? "height" : "width";
            const double p = num(self, pos), s = num(self, size);
            if (start) self.o->props[pos] = As2Value::Num(v), self.o->props[size] = As2Value::Num(p + s - v);
            else self.o->props[size] = As2Value::Num(v - p);
            return As2Value{};
        });
        rectProto->accessors[name] = {As2Value::Obj(getter), As2Value::Obj(setter)};
    };
    edge("top", true, true);
    edge("bottom", true, false);
    edge("left", false, true);
    edge("right", false, false);
    def(rectProto, "contains", [num, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        const double x = vm.ToNumber(arg(a, 0)), y = vm.ToNumber(arg(a, 1));
        const double rx = num(self, "x"), ry = num(self, "y");
        return As2Value::Bool(x >= rx && y >= ry && x < rx + num(self, "width") && y < ry + num(self, "height"));
    });
    // Rectangle methods beyond the above (flash.geom, Flash 8): the Gemini dialog layout uses setEmpty / offset.
    def(rectProto, "setEmpty", [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (self.IsObject())
            for (const char* k : {"x", "y", "width", "height"}) self.o->props[k] = As2Value::Num(0);
        return As2Value{};
    });
    def(rectProto, "offset", [num, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return As2Value{};
        self.o->props["x"] = As2Value::Num(num(self, "x") + vm.ToNumber(arg(a, 0)));
        self.o->props["y"] = As2Value::Num(num(self, "y") + vm.ToNumber(arg(a, 1)));
        return As2Value{};
    });
    def(rectProto, "inflate", [num, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return As2Value{};
        const double dx = vm.ToNumber(arg(a, 0)), dy = vm.ToNumber(arg(a, 1));
        self.o->props["x"] = As2Value::Num(num(self, "x") - dx), self.o->props["y"] = As2Value::Num(num(self, "y") - dy);
        self.o->props["width"] = As2Value::Num(num(self, "width") + 2 * dx);
        self.o->props["height"] = As2Value::Num(num(self, "height") + 2 * dy);
        return As2Value{};
    });
    def(rectProto, "equals", [num, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        const As2Value o = arg(a, 0);
        if (!o.IsObject()) return As2Value::Bool(false);
        for (const char* k : {"x", "y", "width", "height"})
            if (num(self, k) != num(o, k)) return As2Value::Bool(false);
        return As2Value::Bool(true);
    });
    def(rectProto, "intersects", [num, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        const As2Value o = arg(a, 0);
        const double ax = num(self, "x"), ay = num(self, "y"), bx = num(o, "x"), by = num(o, "y");
        return As2Value::Bool(ax < bx + num(o, "width") && bx < ax + num(self, "width") && ay < by + num(o, "height") &&
                              by < ay + num(self, "height"));
    });
    def(rectProto, "toString", [num](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "(x=%g, y=%g, w=%g, h=%g)", num(self, "x"), num(self, "y"), num(self, "width"),
                      num(self, "height"));
        return As2Value::Str(buf);
    });
    geom->props["Point"] = As2Value::Obj(ctorWith(pointProto, [arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return self;
        self.o->props["x"] = As2Value::Num(arg(a, 0).IsUndefined() ? 0 : vm.ToNumber(arg(a, 0)));
        self.o->props["y"] = As2Value::Num(arg(a, 1).IsUndefined() ? 0 : vm.ToNumber(arg(a, 1)));
        return self;
    }));
    // Point methods (flash.geom.Point). The Gemini dialog's Cell keeps size.clone() / offset.clone(): without clone
    // every cell was 0x0 and dialogs collapsed to their 40x44 padding.
    auto makePoint = [this, pointProto](double x, double y) {
        As2Ref p = NewObject(pointProto);
        p->props["x"] = As2Value::Num(x), p->props["y"] = As2Value::Num(y);
        return As2Value::Obj(p);
    };
    def(pointProto, "clone", [num, makePoint](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        return makePoint(num(self, "x"), num(self, "y"));
    });
    def(pointProto, "add", [num, makePoint, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return makePoint(num(self, "x") + num(arg(a, 0), "x"), num(self, "y") + num(arg(a, 0), "y"));
    });
    def(pointProto, "subtract", [num, makePoint, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return makePoint(num(self, "x") - num(arg(a, 0), "x"), num(self, "y") - num(arg(a, 0), "y"));
    });
    def(pointProto, "offset", [num, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return As2Value{};
        self.o->props["x"] = As2Value::Num(num(self, "x") + vm.ToNumber(arg(a, 0)));
        self.o->props["y"] = As2Value::Num(num(self, "y") + vm.ToNumber(arg(a, 1)));
        return As2Value{};
    });
    def(pointProto, "equals", [num, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return As2Value::Bool(arg(a, 0).IsObject() && num(self, "x") == num(arg(a, 0), "x") &&
                              num(self, "y") == num(arg(a, 0), "y"));
    });
    def(pointProto, "toString", [num](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "(x=%g, y=%g)", num(self, "x"), num(self, "y"));
        return As2Value::Str(buf);
    });
    {
        As2Ref lengthGet = NewNative([num](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
            return As2Value::Num(std::hypot(num(self, "x"), num(self, "y")));
        });
        pointProto->accessors["length"] = {As2Value::Obj(lengthGet), As2Value{}};
    }
    def(geom->props["Point"].o, "distance", [num, arg](As2Vm&, const As2Value&, const std::vector<As2Value>& a) {
        return As2Value::Num(std::hypot(num(arg(a, 0), "x") - num(arg(a, 1), "x"), num(arg(a, 0), "y") - num(arg(a, 1), "y")));
    });
    flash->props["geom"] = As2Value::Obj(geom);
    // TextFormat, Color, Sound, Date: constructible placeholders with the members the movies touch
    As2Ref tfProto = NewObject(objectProto_);
    G->props["TextFormat"] = As2Value::Obj(ctorWith(tfProto, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; }));
    As2Ref soundProto = NewObject(objectProto_);
    for (const char* n : {"attachSound", "start", "stop", "setVolume", "setPan"}) def(soundProto, n, noop);
    G->props["Sound"] = As2Value::Obj(ctorWith(soundProto, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; }));
    As2Ref dateProto = NewObject(objectProto_);
    def(dateProto, "getTime", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Num(double(time_ * 1000)); });
    G->props["Date"] = As2Value::Obj(ctorWith(dateProto, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; }));
    As2Ref colorProto = NewObject(objectProto_);
    def(colorProto, "setRGB", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        As2Value t = vm.Get(self, "__target");
        if (t.IsObject() && t.o->clip && !a.empty()) {
            uint32_t rgb = uint32_t(vm.ToNumber(a[0]));
            SgfxCxform& cx = t.o->clip->cxform;
            cx.mult[0] = cx.mult[1] = cx.mult[2] = 0;
            cx.add[0] = float(rgb >> 16 & 0xFF), cx.add[1] = float(rgb >> 8 & 0xFF), cx.add[2] = float(rgb & 0xFF);
        }
        return As2Value{};
    });
    G->props["Color"] = As2Value::Obj(ctorWith(colorProto, [](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        if (self.IsObject() && !a.empty()) self.o->props["__target"] = a[0];
        return self;
    }));

    // MovieClip
    As2Ref clipCtor = ctorWith(clipProto_, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; });
    G->props["MovieClip"] = As2Value::Obj(clipCtor);
    auto clipOf = [](const As2Value& self) -> SgfxInstance* { return self.IsObject() ? self.o->clip : nullptr; };
    auto frameArg = [](As2Vm& vm, SgfxInstance& c, const As2Value& v) -> int {
        if (v.type == As2Value::Type::String && !v.s.empty() && !std::isdigit(static_cast<unsigned char>(v.s[0]))) {
            if (!c.sprite) return -1;
            auto it = c.sprite->labels.find(v.s);
            return it != c.sprite->labels.end() ? it->second : -1;
        }
        // NaN (undefined, e.g. refreshMenu's gotoAndPlay(up) with `up` unset) and frames < 1 are ignored, as in Flash.
        const double n = vm.ToNumber(v);
        if (!std::isfinite(n) || n < 1) return -1;
        return int(std::min(n, 1e6)) - 1;
    };
    // GFx tween extension: tweenTo(duration, {prop: to, ...}, ease) / tweenFrom(duration, {prop: from}, ease) /
    // tweenEnd(callComplete). A new tween on a clip replaces the properties it shares with a running one.
    auto startTween = [this, arg](const As2Value& self, const std::vector<As2Value>& a, bool fromValues) {
        if (!self.IsObject() || !self.o->clip) return As2Value::Bool(false);
        const As2Value props = arg(a, 1);
        if (!props.IsObject()) return As2Value::Bool(false);
        Tween tw;
        tw.id = nextTweenId_++;
        tw.clip = self.o;
        tw.duration = float(std::max(0.0, ToNumber(arg(a, 0))));
        tw.ease = arg(a, 2);
        for (const auto& [name, v] : props.o->props) {
            const double current = ToNumber(Get(self, name)), given = ToNumber(v);
            if (fromValues) {
                Set(self, name, As2Value::Num(given));
                tw.props.push_back({name, given, current});
            } else {
                tw.props.push_back({name, current, given});
            }
        }
        for (Tween& other : tweens_)  // the newest tween owns its properties
            if (other.clip == tw.clip)
                other.props.erase(std::remove_if(other.props.begin(), other.props.end(), [&](const auto& p) {
                    return std::any_of(tw.props.begin(), tw.props.end(),
                                       [&](const auto& q) { return std::get<0>(q) == std::get<0>(p); });
                }), other.props.end());
        tweens_.push_back(std::move(tw));
        return As2Value::Bool(true);
    };
    def(clipProto_, "tweenTo", [startTween](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return startTween(self, a, false);
    });
    def(clipProto_, "tweenFrom", [startTween](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        return startTween(self, a, true);
    });
    def(clipProto_, "tweenEnd", [this, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (!self.IsObject()) return As2Value{};
        for (Tween& tw : tweens_)
            if (tw.clip == self.o) tw.elapsed = tw.duration;  // finishes on the next tick
        if (!vm.ToBool(arg(a, 0)))
            for (Tween& tw : tweens_)
                if (tw.clip == self.o) tw.duration = tw.elapsed;
        return As2Value{};
    });
    def(clipProto_, "gotoAndStop", [this, clipOf, frameArg, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (SgfxInstance* c = clipOf(self)) {
            int fr = frameArg(vm, *c, arg(a, 0));
            if (fr >= 0) player_.GotoFrame(*c, fr, false);
        }
        return As2Value{};
    });
    def(clipProto_, "gotoAndPlay", [this, clipOf, frameArg, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        if (SgfxInstance* c = clipOf(self)) {
            int fr = frameArg(vm, *c, arg(a, 0));
            if (fr >= 0) player_.GotoFrame(*c, fr, true);
        }
        return As2Value{};
    });
    def(clipProto_, "play", [clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* c = clipOf(self)) c->playing = true;
        return As2Value{};
    });
    def(clipProto_, "stop", [clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* c = clipOf(self)) c->playing = false;
        return As2Value{};
    });
    def(clipProto_, "nextFrame", [this, clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* c = clipOf(self)) player_.GotoFrame(*c, c->frame + 1, false);
        return As2Value{};
    });
    def(clipProto_, "prevFrame", [this, clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* c = clipOf(self)) player_.GotoFrame(*c, std::max(0, c->frame - 1), false);
        return As2Value{};
    });
    def(clipProto_, "getDepth", [clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        SgfxInstance* c = clipOf(self);
        return As2Value::Num(c ? c->depth : 0);
    });
    def(clipProto_, "getNextHighestDepth", [clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        SgfxInstance* c = clipOf(self);
        return As2Value::Num(c && !c->children.empty() ? std::max(0, c->children.rbegin()->first + 1) : 0);
    });
    def(clipProto_, "getInstanceAtDepth", [this, clipOf](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c || a.empty()) return As2Value{};
        auto it = c->children.find(int(vm.ToNumber(a[0])));
        return it == c->children.end() ? As2Value{} : As2Value::Obj(ClipObject(*it->second));
    });
    def(clipProto_, "attachMovie", [this, clipOf, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c) return As2Value{};
        auto ex = player_.movie().exports.find(vm.ToString(arg(a, 0)));
        if (ex == player_.movie().exports.end()) return As2Value{};
        SgfxInstance* inst = player_.Attach(*c, ex->second, vm.ToString(arg(a, 1)), int(vm.ToNumber(arg(a, 2))));
        As2Ref o = ClipObject(*inst);
        As2Value init = arg(a, 3);
        if (init.IsObject())
            for (const auto& [k, v] : init.o->props) Set(As2Value::Obj(o), k, v);
        return As2Value::Obj(o);
    });
    // duplicateMovieClip(name, depth[, init]): a new instance of the clip's character in the same parent, with its
    // transform, colour and visibility (e.g. UI_menu2/result.sgfx builds its 30 scoreboard rows this way).
    def(clipProto_, "duplicateMovieClip", [this, clipOf, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c || !c->parent || !c->character) return As2Value{};
        SgfxInstance* inst = player_.Attach(*c->parent, c->character, vm.ToString(arg(a, 0)), int(vm.ToNumber(arg(a, 1))));
        if (!inst) return As2Value{};
        inst->matrix = c->matrix, inst->cxform = c->cxform, inst->visible = c->visible;
        inst->blend = c->blend, inst->filters = c->filters;
        As2Ref o = ClipObject(*inst);
        As2Value init = arg(a, 2);
        if (init.IsObject())
            for (const auto& [k, v] : init.o->props) Set(As2Value::Obj(o), k, v);
        return As2Value::Obj(o);
    });
    def(clipProto_, "createEmptyMovieClip", [this, clipOf, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c) return As2Value{};
        SgfxInstance* inst = player_.Attach(*c, 0, vm.ToString(arg(a, 0)), int(vm.ToNumber(arg(a, 1))));
        return As2Value::Obj(ClipObject(*inst));
    });
    def(clipProto_, "createTextField", [this, clipOf, arg](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c) return As2Value{};
        SgfxText def;
        def.bounds = {0, 0, float(vm.ToNumber(arg(a, 4)) * 20), float(vm.ToNumber(arg(a, 5)) * 20)};
        def.rgba = 0xFFFFFFFF;
        SgfxInstance* inst = player_.AttachText(*c, vm.ToString(arg(a, 0)), int(vm.ToNumber(arg(a, 1))), def);
        inst->matrix.tx = float(vm.ToNumber(arg(a, 2)) * 20), inst->matrix.ty = float(vm.ToNumber(arg(a, 3)) * 20);
        return As2Value::Obj(ClipObject(*inst));
    });
    def(clipProto_, "removeMovieClip", [this, clipOf](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* c = clipOf(self); c && c->parent) player_.Remove(*c);
        return As2Value{};
    });
    def(clipProto_, "swapDepths", [this, clipOf](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* c = clipOf(self);
        if (!c || a.empty()) return As2Value{};
        int d = a[0].IsObject() && a[0].o->clip ? a[0].o->clip->depth : int(vm.ToNumber(a[0]));
        player_.SwapDepths(*c, d);
        return As2Value{};
    });
    def(clipProto_, "getBounds", [this, clipOf](As2Vm& vm, const As2Value& self, const std::vector<As2Value>&) {
        As2Ref b = NewObject();
        SgfxInstance* c = clipOf(self);
        double w = c ? ToNumber(GetProp(c, 8)) : 0, h = c ? ToNumber(GetProp(c, 9)) : 0;
        b->props["xMin"] = As2Value::Num(0), b->props["yMin"] = As2Value::Num(0);
        b->props["xMax"] = As2Value::Num(w), b->props["yMax"] = As2Value::Num(h);
        (void)vm;
        return As2Value::Obj(b);
    });
    auto transformPoint = [this, clipOf](const As2Value& self, const As2Value& pt, bool toGlobal) {
        SgfxInstance* c = clipOf(self);
        if (!c || !pt.IsObject()) return;
        SgfxMatrix m;
        for (SgfxInstance* p = c; p && p->parent; p = p->parent) m = p->matrix * m;
        double x = ToNumber(Get(pt, "x")) * 20, y = ToNumber(Get(pt, "y")) * 20;
        if (toGlobal) {
            Set(pt, "x", As2Value::Num((m.a * x + m.c * y + m.tx) / 20));
            Set(pt, "y", As2Value::Num((m.b * x + m.d * y + m.ty) / 20));
        } else {
            const double det = m.a * m.d - m.b * m.c;
            if (std::fabs(det) < 1e-9) return;
            const double dx = x - m.tx, dy = y - m.ty;
            Set(pt, "x", As2Value::Num((m.d * dx - m.c * dy) / det / 20));
            Set(pt, "y", As2Value::Num((-m.b * dx + m.a * dy) / det / 20));
        }
    };
    def(clipProto_, "localToGlobal", [transformPoint, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        transformPoint(self, arg(a, 0), true);
        return As2Value{};
    });
    def(clipProto_, "globalToLocal", [transformPoint, arg](As2Vm&, const As2Value& self, const std::vector<As2Value>& a) {
        transformPoint(self, arg(a, 0), false);
        return As2Value{};
    });
    def(clipProto_, "hitTest", [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Bool(false); });
    for (const char* n : {"setMask", "startDrag", "stopDrag", "lineStyle", "beginFill", "endFill", "moveTo", "lineTo", "clear",
                          "curveTo", "beginGradientFill", "attachAudio"})
        def(clipProto_, n, noop);
    def(clipProto_, "loadMovie", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* inst = self.IsObject() ? self.o->clip : nullptr;
        const std::string url = a.empty() ? std::string() : vm.ToString(a[0]);
        if (inst && vm.onLoadMovie && !vm.onLoadMovie(*inst, url) && vm.onTrace) vm.onTrace("loadMovie " + url + ": no provider");
        return As2Value{};
    });
    def(clipProto_, "unloadMovie", [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) {
        if (SgfxInstance* inst = self.IsObject() ? self.o->clip : nullptr) inst->loadedImage.clear();
        return As2Value{};
    });
    // TextField
    As2Ref textCtor = ctorWith(textProto_, [](As2Vm&, const As2Value& self, const std::vector<As2Value>&) { return self; });
    G->props["TextField"] = As2Value::Obj(textCtor);
    for (const char* n : {"setNewTextFormat", "replaceSel", "removeTextField"}) def(textProto_, n, noop);
    // setTextFormat: the format's align ("left" / "right" / "center") is applied to the field; other members ignored.
    def(textProto_, "setTextFormat", [](As2Vm& vm, const As2Value& self, const std::vector<As2Value>& a) {
        SgfxInstance* inst = self.IsObject() ? self.o->clip : nullptr;
        if (inst && !a.empty() && a.back().IsObject()) {
            const std::string align = vm.ToString(vm.Get(a.back(), "align"));
            if (align == "left") inst->alignOverride = 0;
            else if (align == "right") inst->alignOverride = 1;
            else if (align == "center") inst->alignOverride = 2;
        }
        return As2Value{};
    });
    def(textProto_, "getTextFormat", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Obj(NewObject()); });
    def(textProto_, "getNewTextFormat", [this](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value::Obj(NewObject()); });
}

// ---------------------------------------------------------------------------------------------- input and focus

void As2Vm::KeyEvent(int code, bool down, int controller) {
    lastKey_ = code;
    keysDown_[code] = down;
    const std::vector<As2Value> listeners = keyListeners_;  // listeners may remove themselves
    for (const As2Value& l : listeners) {
        instructions = 0;
        try {
            CallMethod(l, down ? "onKeyDown" : "onKeyUp", {As2Value::Num(controller)});
        } catch (...) {
            ++errors;
        }
    }
}

SgfxInstance* As2Vm::Focus(int) const { return focus_ && focus_->clip ? focus_->clip : nullptr; }

void As2Vm::SetFocus(SgfxInstance* inst, int controller) {
    SgfxInstance* old = Focus();
    if (old == inst) return;
    const As2Value oldV = old ? As2Value::Obj(ClipObject(*old)) : As2Value::Null();
    const As2Value newV = inst ? As2Value::Obj(ClipObject(*inst)) : As2Value::Null();
    focus_ = inst ? newV.o : nullptr;
    if (onFocusLog)
        onFocusLog("focus " + (old ? old->Path() : std::string("(none)")) + " -> " + (inst ? inst->Path() : std::string("(none)")));
    auto call = [&](const As2Value& obj, const char* name, std::vector<As2Value> args) {
        if (!obj.IsObject()) return;
        const As2Value fn = Get(obj, name);
        if (!fn.IsObject()) return;
        instructions = 0;
        try {
            Call(fn, obj, args);
        } catch (...) {
            ++errors;
        }
    };
    call(oldV, "onKillFocus", {newV});
    call(newV, "onSetFocus", {oldV});
    const std::vector<As2Value> listeners = selectionListeners_;
    for (const As2Value& l : listeners) call(l, "onSetFocus", {oldV, newV, As2Value::Num(controller)});
}

namespace {
void Grow(SgfxRect& r, bool& any, const SgfxRect& b, const SgfxMatrix& m) {
    const float xs[2] = {b.xmin, b.xmax}, ys[2] = {b.ymin, b.ymax};
    for (float x : xs)
        for (float y : ys) {
            const float px = m.a * x + m.c * y + m.tx, py = m.b * x + m.d * y + m.ty;
            if (!any) r = {px, py, px, py}, any = true;
            r.xmin = std::min(r.xmin, px), r.xmax = std::max(r.xmax, px);
            r.ymin = std::min(r.ymin, py), r.ymax = std::max(r.ymax, py);
        }
}
}  // namespace

bool As2Vm::LocalBounds(const SgfxInstance& c, SgfxRect& out) const {
    const SgfxMovie& mv = player_.movie();
    if (c.kind == SgfxInstance::Kind::Shape) {
        auto it = mv.shapes.find(c.character);
        if (it == mv.shapes.end()) return false;
        out = it->second.bounds;
        return true;
    }
    if (c.kind == SgfxInstance::Kind::Text) {
        if (c.hasTextBounds) {  // box resized by script (_width / _height)
            out = c.textBounds;
            return true;
        }
        auto it = mv.texts.find(c.character);
        if (it != mv.texts.end()) {
            out = it->second.bounds;
            return true;
        }
        auto st = player_.scriptTexts.find(&c);
        if (st == player_.scriptTexts.end()) return false;
        out = st->second.bounds;
        return true;
    }
    bool any = false;
    SgfxRect r;
    for (const auto& [d, ch] : c.children) {
        if (ch->clipDepth) continue;  // masks do not add to bounds
        SgfxRect b;
        if (LocalBounds(*ch, b)) Grow(r, any, b, ch->matrix);
    }
    if (any) out = r;
    return any;
}

// Bounds of the graphics only: shapes at any depth through nested clips, text fields excluded (see GetProp _width).
bool As2Vm::GraphicBounds(const SgfxInstance& c, SgfxRect& out) const {
    if (c.kind == SgfxInstance::Kind::Shape) {
        auto it = player_.movie().shapes.find(c.character);
        if (it == player_.movie().shapes.end()) return false;
        out = it->second.bounds;
        return true;
    }
    if (c.kind != SgfxInstance::Kind::Sprite) return false;
    bool any = false;
    SgfxRect r;
    for (const auto& [d, ch] : c.children) {
        if (ch->clipDepth) continue;
        SgfxRect b;
        if (GraphicBounds(*ch, b)) Grow(r, any, b, ch->matrix);
    }
    if (any) out = r;
    return any;
}

bool As2Vm::GlobalBounds(const SgfxInstance& c, SgfxRect& out) const {
    SgfxRect b;
    if (!LocalBounds(c, b)) return false;
    SgfxMatrix m;
    for (const SgfxInstance* p = &c; p && p->parent; p = p->parent) m = p->matrix * m;
    bool any = false;
    Grow(out, any, b, m);
    return any;
}

bool As2Vm::Focusable(SgfxInstance& c) {
    if (c.kind != SgfxInstance::Kind::Sprite || !c.script) return false;
    for (const SgfxInstance* p = &c; p; p = p->parent)
        if (!p->visible) return false;
    const As2Value self = As2Value::Obj(ClipObject(c));
    const As2Value tab = Get(self, "tabEnabled");
    if (tab.type == As2Value::Type::Bool || tab.type == As2Value::Type::Number) return ToBool(tab);
    return ToBool(Get(self, "focusEnabled"));
}

// Directional search over focusable clips. ASSUMED geometry (Scaleform's exact scoring is not recovered): a candidate
// must lie beyond the current focus's centre in the direction of travel; candidates overlapping the current focus on
// the cross axis win over others, then the smallest distance along the axis plus twice the cross offset. With loop,
// an empty result wraps to the farthest candidate on the opposite side. "tab"/"shifttab" use reading order.
SgfxInstance* As2Vm::FindFocus(const std::string& nav, SgfxInstance* context, bool loop, int controller) {
    std::vector<SgfxInstance*> all;
    std::function<void(SgfxInstance&)> walk = [&](SgfxInstance& c) {
        for (auto& [d, ch] : c.children) {
            if (ch->kind != SgfxInstance::Kind::Sprite) continue;
            if (Focusable(*ch)) all.push_back(ch.get());
            const As2Value tc = ch->script ? Get(As2Value::Obj(ClipObject(*ch)), "tabChildren") : As2Value{};
            if (!(tc.type == As2Value::Type::Bool && !tc.b)) walk(*ch);
        }
    };
    walk(context ? *context : player_.Root());
    SgfxInstance* cur = Focus(controller);
    std::vector<std::pair<SgfxInstance*, SgfxRect>> cands;
    for (SgfxInstance* c : all) {
        SgfxRect b;
        if (c != cur && GlobalBounds(*c, b)) cands.push_back({c, b});
    }
    if (cands.empty()) return nullptr;
    SgfxRect cr;
    if (!cur || !GlobalBounds(*cur, cr)) {  // nothing focused: the top-left candidate
        auto best = std::min_element(cands.begin(), cands.end(), [](const auto& x, const auto& y) {
            return std::make_pair(x.second.ymin, x.second.xmin) < std::make_pair(y.second.ymin, y.second.xmin);
        });
        return best->first;
    }
    const float cx = (cr.xmin + cr.xmax) / 2, cy = (cr.ymin + cr.ymax) / 2;
    if (nav == "tab" || nav == "shifttab") {
        auto key = [](const SgfxRect& r) { return std::make_pair((r.ymin + r.ymax) / 2, (r.xmin + r.xmax) / 2); };
        std::sort(cands.begin(), cands.end(), [&](const auto& x, const auto& y) { return key(x.second) < key(y.second); });
        const auto me = std::make_pair(cy, cx);
        if (nav == "tab") {
            for (auto& c : cands)
                if (key(c.second) > me) return c.first;
            return loop ? cands.front().first : nullptr;
        }
        for (auto it = cands.rbegin(); it != cands.rend(); ++it)
            if (key(it->second) < me) return it->first;
        return loop ? cands.back().first : nullptr;
    }
    int dx = 0, dy = 0;
    if (nav == "up") dy = -1;
    else if (nav == "down") dy = 1;
    else if (nav == "left") dx = -1;
    else if (nav == "right") dx = 1;
    else return nullptr;
    for (int pass = 0; pass < (loop ? 2 : 1); ++pass) {
        const bool wrap = pass == 1;
        SgfxInstance* best = nullptr;
        double bestScore = 0;
        for (auto& [c, b] : cands) {
            const float bx = (b.xmin + b.xmax) / 2, by = (b.ymin + b.ymax) / 2;
            const float along = dx ? (bx - cx) * float(dx) : (by - cy) * float(dy);
            const float cross = dx ? std::fabs(by - cy) : std::fabs(bx - cx);
            const bool overlap = dx ? (b.ymin < cr.ymax && b.ymax > cr.ymin) : (b.xmin < cr.xmax && b.xmax > cr.xmin);
            if (wrap ? along >= -1 : along <= 1) continue;
            // forward: the nearest ahead (smallest positive along); wrap: the farthest behind (most negative along)
            const double s = (overlap ? 0.0 : 1e9) + double(along) + 2.0 * cross;
            if (!best || s < bestScore) best = c, bestScore = s;
        }
        if (best) return best;
    }
    return nullptr;
}

}  // namespace hw
