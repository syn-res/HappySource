// ActionScript 2 interpreter for the original GFx movies (sgfx.h / sgfx_player.h): our own implementation of the
// SWF action model (SWF 10 rules: case-sensitive names), enough to run the movies' frame scripts and the CLIK
// component classes compiled into their DoInitAction blocks. No Adobe or Scaleform code.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "sgfx_player.h"

namespace hw {

struct As2Object;
using As2Ref = std::shared_ptr<As2Object>;

struct As2Value {
    enum class Type { Undefined, Null, Bool, Number, String, Object } type = Type::Undefined;
    bool b = false;
    double n = 0;
    std::string s;
    As2Ref o;

    static As2Value Num(double v) { As2Value x; x.type = Type::Number; x.n = v; return x; }
    static As2Value Str(std::string v) { As2Value x; x.type = Type::String; x.s = std::move(v); return x; }
    static As2Value Bool(bool v) { As2Value x; x.type = Type::Bool; x.b = v; return x; }
    static As2Value Obj(As2Ref v) { As2Value x; if (v) x.type = Type::Object, x.o = std::move(v); else x.type = Type::Null; return x; }
    static As2Value Null() { As2Value x; x.type = Type::Null; return x; }
    bool IsUndefined() const { return type == Type::Undefined; }
    bool IsObject() const { return type == Type::Object && o; }
};

class As2Vm;
using As2Native = std::function<As2Value(As2Vm& vm, const As2Value& self, const std::vector<As2Value>& args)>;

struct As2Function {
    Bytes code;                                       // body
    std::vector<std::pair<int, std::string>> params;  // (register or 0, name)
    int registers = 4;
    uint16_t flags = 0;                               // DefineFunction2 preload flags (0 for DefineFunction)
    bool v2 = false;
    std::vector<As2Ref> scope;                        // captured scope chain (innermost last)
    std::vector<std::string> constants;               // constant pool in effect at definition
    SgfxInstance* target = nullptr;                   // timeline the function was defined on
    As2Native native;
};

struct As2Object {
    std::map<std::string, As2Value> props;
    std::map<std::string, std::pair<As2Value, As2Value>> accessors;  // addProperty: (getter, setter)
    As2Ref proto;                                      // __proto__
    std::shared_ptr<As2Function> function;             // callable
    std::vector<As2Value> array;                       // Array storage (when isArray)
    bool isArray = false;
    SgfxInstance* clip = nullptr;                      // MovieClip / TextField binding
    As2Ref superProto;                                 // super object: lookup starts here
    As2Ref superCtor;                                  //               constructor for super()
    As2Value superThis;                                //               bound this
};

class As2Vm {
public:
    explicit As2Vm(SgfxPlayer& player);
    // Runs the movie's DoInitAction blocks (class definitions); call once before the first frame plays.
    void RunInitActions();
    // Frame action block on a timeline.
    void RunActions(SgfxInstance& clip, const Bytes& code);
    // Per movie frame: pending onLoad events, onEnterFrame handlers and intervals. Call after SgfxPlayer::Advance.
    void Tick(float dt);
    // onLoad for class-bound instances created since the last call (also run by Tick). Call after SgfxPlayer::Start.
    void FlushLoads();

    // Values
    As2Ref NewObject(As2Ref proto = nullptr);
    As2Ref NewArray(std::vector<As2Value> items = {});
    As2Ref NewNative(As2Native fn);
    As2Ref ClipObject(SgfxInstance& inst);  // the object bound to an instance (created on demand)
    As2Value Get(const As2Value& obj, const std::string& name);
    void Set(const As2Value& obj, const std::string& name, const As2Value& v);
    As2Value Call(const As2Value& fn, const As2Value& self, const std::vector<As2Value>& args);
    As2Value CallAccessor(const As2Value& fn, const As2Value& self, As2Object* owner, const std::vector<As2Value>& args);
    As2Value CallMethod(const As2Value& obj, const std::string& name, const std::vector<As2Value>& args);
    As2Value Construct(const As2Value& ctor, const std::vector<As2Value>& args);  // `new ctor(args...)`
    std::string ToString(const As2Value& v);
    double ToNumber(const As2Value& v);
    bool ToBool(const As2Value& v);
    As2Ref global() { return global_; }
    // Names of an object's own properties that hold functions (diagnostics: the movie's API surface).
    std::vector<std::string> FunctionNames(const As2Value& obj);

    // Input. The host feeds Flash key codes (keyboard VK codes; gamepad buttons as the codes the movies' own tables
    // use: A 96 .. Back 107); Key listeners get onKeyDown/onKeyUp(controllerIdx) and Key.getCode() returns `code`.
    void KeyEvent(int code, bool down, int controller = 0);
    // Scaleform Selection focus, one focus per focus group (every controller is in group 0).
    SgfxInstance* Focus(int controller = 0) const;
    void SetFocus(SgfxInstance* inst, int controller = 0);
    // Bounds of an instance in stage twips (union of its shapes/texts through all child matrices); false if empty.
    bool GlobalBounds(const SgfxInstance& inst, SgfxRect& out) const;
    bool LocalBounds(const SgfxInstance& inst, SgfxRect& out) const;
    bool GraphicBounds(const SgfxInstance& inst, SgfxRect& out) const;  // shapes only, text excluded
    // Directional focus search (Selection.findFocus): nav "up"/"down"/"left"/"right"/"tab"/"shifttab".
    SgfxInstance* FindFocus(const std::string& nav, SgfxInstance* context, bool loop, int controller = 0);
    std::function<void(const std::string& what)> onFocusLog;  // focus changes, for logs and tests
    // TextField.textWidth / textHeight (pixels): measured by the host with the shown font and translation.
    std::function<bool(const SgfxInstance& text, float& width, float& height)> onMeasureText;

    // Hooks to the game (Scaleform ExternalInterface.call / fscommand): name, args.
    std::function<As2Value(const std::string& name, const std::vector<As2Value>& args)> onExternal;
    std::function<void(const std::string& text)> onTrace;
    // MovieClip.loadMovie(url): the host resolves the URL (e.g. "img://minimap_") and fills inst.loadedImage /
    // loadedW / loadedH; returns false if it cannot (the call is then a no-op, as before).
    std::function<bool(SgfxInstance& inst, const std::string& url)> onLoadMovie;
    size_t errors = 0, instructions = 0;

private:
    struct Frame;
    As2Value Execute(const Bytes& code, size_t start, size_t end, Frame& f);
    As2Value Lookup(Frame& f, const std::string& name);
    void Assign(Frame& f, const std::string& name, const As2Value& v);
    As2Value GetProp(SgfxInstance* inst, int index);
    void SetProp(SgfxInstance* inst, int index, const As2Value& v);
    As2Value ResolvePath(Frame& f, const std::string& path);
    SgfxInstance* TargetOf(Frame& f, const As2Value& v);
    void InstallNatives();
    void BindClass(SgfxInstance& inst);
    void AttachClassPrototype(SgfxInstance& inst);
    As2Value ClassOf(const SgfxInstance& inst);
    bool Equals(const As2Value& a, const As2Value& b);
    As2Value ToPrimitive(const As2Value& v);

    SgfxPlayer& player_;
    As2Ref global_, objectProto_, functionProto_, arrayProto_, stringProto_, clipProto_, textProto_;
    std::map<std::string, As2Value> registry_;  // Object.registerClass: symbol name -> constructor
    std::map<uint16_t, As2Value> registryById_;  // the same by character id (per-movie names resolved)
    const std::map<std::string, uint16_t>* initExports_ = nullptr;  // names in effect while init blocks run
    struct Interval {
        int id;
        As2Value fn, self;
        std::string method;
        std::vector<As2Value> args;
        float period, next;
    };
    std::vector<Interval> intervals_;
    // GFx MovieClip.tweenTo / tweenFrom (Scaleform extension): properties eased over `duration` seconds with an
    // mx.transitions easing function (t, b, c, d); onTweenComplete is called on the clip at the end.
    struct Tween {
        uint64_t id = 0;  // stable identity: movie code run during a tick may reallocate tweens_
        As2Ref clip;
        float duration = 0, elapsed = 0;
        As2Value ease;
        std::vector<std::tuple<std::string, double, double>> props;  // name, from, to
    };
    std::vector<Tween> tweens_;
    uint64_t nextTweenId_ = 1;
    Tween* FindTween(uint64_t id);
    void TickTweens(float dt);
    std::vector<As2Value> keyListeners_, selectionListeners_;
    std::map<int, bool> keysDown_;
    int lastKey_ = 0;
    As2Ref focus_;  // focus group 0
    std::vector<As2Ref> pendingLoads_;
    bool Focusable(SgfxInstance& inst);
    int nextInterval_ = 1;
    float time_ = 0;
    int depth_ = 0;
};

}  // namespace hw
