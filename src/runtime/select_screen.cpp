#include "select_screen.h"

#include <cstdio>
#include <functional>

#include "sgfx_player.h"

namespace hw {

namespace {
std::string Args(As2Vm& vm, const std::vector<As2Value>& a) {
    std::string s;
    for (const auto& v : a) s += (s.empty() ? "" : ", ") + (v.IsObject() ? std::string("[object]") : vm.ToString(v));
    return s;
}
}  // namespace

void SelectScreen::Proxy(const std::string& path, const std::string& name, As2Native fn) {
    As2Value o = As2Value::Obj(vm_.global());
    for (size_t pos = 0; pos <= path.size();) {
        const size_t dot = path.find('.', pos);
        o = vm_.Get(o, path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos));
        if (!o.IsObject()) {
            Log("select proxy " + path + " missing");
            return;
        }
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    const std::string label = path.substr(0, path.size() - 7) + "." + name;  // "Data.Core.getCharaNum"
    vm_.Set(o, name, As2Value::Obj(vm_.NewNative([this, label, fn](As2Vm& vm, const As2Value& self,
                                                                    const std::vector<As2Value>& a) {
        const As2Value r = fn(vm, self, a);
        Log("select proxy " + label + "(" + Args(vm, a) + ") -> " + (r.IsObject() ? "[object]" : vm.ToString(r)));
        return r;
    })));
}

// requestChara: index 0 is the movie's own player_ object; others are allocated from the movie's Data.Others
// (players) / Data.Bot pools and initialised by their own random(), as the sample fallback does, then the known fields
// are overwritten from the match. Which fields the native writes is open; the names used are the movie's own.
As2Value SelectScreen::Chara(const As2Value& core, int index) {
    if (index < 0 || index >= int(data_.charas.size())) return As2Value::Null();
    const SelectChara& c = data_.charas[size_t(index)];
    As2Value obj;
    if (index == 0) {
        obj = vm_.Get(core, "player_");
    } else {
        const As2Value data = vm_.Get(As2Value::Obj(vm_.global()), "Data");
        const As2Value pool = vm_.Get(vm_.Get(data, c.bot ? "Bot" : "Others"), "stack_");
        obj = vm_.CallMethod(pool, "alloc", {});
    }
    if (!obj.IsObject()) return As2Value::Null();
    vm_.CallMethod(obj, "random", {});
    if (!dumped_) {  // research aid: the fields the movie's own initialiser sets
        dumped_ = true;
        std::string s;
        for (const auto& [k, v] : obj.o->props)
            if (!(v.IsObject() && v.o->function)) s += " " + k + "=" + (v.IsObject() ? "[object]" : vm_.ToString(v));
        Log("select chara fields:" + s);
    }
    // The movie's own chara fields (from its random() initialiser): tag_ name, team_, lv_, jobFrame_ (class icon
    // frame: job + 1, INFERRED from the sample's 1..3 range), dead_, killNum_, deadNum_, score_.
    vm_.Set(obj, "tag_", As2Value::Str(c.name));
    vm_.Set(obj, "team_", As2Value::Num(c.team));
    vm_.Set(obj, "lv_", As2Value::Num(c.level));
    vm_.Set(obj, "jobFrame_", As2Value::Num(c.job + 1));
    vm_.Set(obj, "dead_", As2Value::Bool(!c.alive));
    vm_.Set(obj, "killNum_", As2Value::Num(c.kills));
    vm_.Set(obj, "deadNum_", As2Value::Num(c.deaths));
    vm_.Set(obj, "score_", As2Value::Num(c.score));
    SetPos(obj, c.x, c.y);
    return obj;
}

// Map positions: the map image clip (core.composite.map.top.core._image) sits at (-217, -217) from the map centre,
// so the native's img://minimap_ image is a 434 px square centred on it: stage map 0..1 -> -217..217 on both axes
// (the movie's sample randomParameter draws y only within +-155, the panel's visible height).
void SelectScreen::SetPos(const As2Value& obj, float u, float v) {
    const As2Value pos = vm_.Get(obj, "pos_");
    if (!pos.IsObject()) return;
    vm_.Set(pos, "x", As2Value::Num((u - 0.5f) * 434));
    vm_.Set(pos, "y", As2Value::Num((v - 0.5f) * 434));
}

// requestCastle(team: 0 friend, 1 enemy) / requestTower(i): the movie's own Data.Castle / Data.Tower pool objects
// (fields from their initialisers: team_ 0 friend / 1 enemy / 2 nobody, pos_, appeal_, no_ for towers).
As2Value SelectScreen::Building(bool castle, int index) {
    const As2Value data = vm_.Get(As2Value::Obj(vm_.global()), "Data");
    const As2Value obj = vm_.CallMethod(vm_.Get(vm_.Get(data, castle ? "Castle" : "Tower"), "stack_"), "alloc", {});
    if (!obj.IsObject()) return As2Value::Null();
    vm_.CallMethod(obj, "random", {});
    const SelectTower* b = nullptr;
    if (castle) {
        for (const auto& t : data_.castles)
            if (t.team == index) b = &t;
    } else if (index >= 0 && index < int(data_.towers.size())) {
        b = &data_.towers[size_t(index)];
        vm_.Set(obj, "no_", As2Value::Num(b->number));
    }
    if (b) {
        vm_.Set(obj, "team_", As2Value::Num(b->team));
        SetPos(obj, b->x, b->y);
        buildingTags_[obj.o.get()] = b->tag;
    }
    vm_.Set(obj, "appeal_", As2Value::Bool(false));
    return obj;
}

void SelectScreen::Bind(const SelectData& data) {
    data_ = data;
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    vm_.Set(root, "fromApp", As2Value::Str("WINDOWS"));  // debug = !fromApp (core.stanby)
    const std::string core = "Data.Core.proxy_", pc = "State.Protocol.Core.proxy_";
    const std::string sel = "State.Protocol.Selected.proxy_", death = "State.Protocol.Death.proxy_";
    auto num = [](double v) { return As2Value::Num(v); };
    Proxy(core, "getCharaNum", [this, num](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return num(double(data_.charas.size()));
    });
    Proxy(core, "requestChara", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return a.empty() ? As2Value::Null() : Chara(a[0], int(vm.ToNumber(a.back())));
    });
    Proxy(core, "getTowerNum", [this, num](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return num(double(data_.towers.size()));
    });
    // requestCastle(owner, owner, team) / requestTower(owner, owner, i): the movie's own Data.Castle / Data.Tower
    // pool objects, initialised by their random(), fields overwritten from the match (see Building()).
    Proxy(core, "requestCastle", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return a.empty() ? As2Value::Null() : Building(true, int(vm.ToNumber(a.back())));
    });
    Proxy(core, "requestTower", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        return a.empty() ? As2Value::Null() : Building(false, int(vm.ToNumber(a.back())));
    });
    Proxy(pc, "gameTime", [this, num](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return num(data_.gameTime); });
    Proxy(pc, "respownTime", [this, num](As2Vm&, const As2Value&, const std::vector<As2Value>&) {
        return num(data_.respawnTime);
    });
    Proxy(pc, "signboard", [num](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return num(0); });
    for (const char* n : {"onCreate", "changeDescription", "description", "toPlayerInfoFromRespown", "toPlayerInfoFromViewList"})
        Proxy(pc, n, [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; });
    for (const char* n : {"toSortie", "toTransport", "toGame"}) {
        const std::string how = n;
        Proxy(pc, n, [this, how](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
            int job = data_.job, set = 0;
            std::string tag;
            if (!a.empty() && a[0].IsObject()) {
                job = int(vm.ToNumber(vm.Get(a[0], "job_"))), set = int(vm.ToNumber(vm.Get(a[0], "set_")));
                const As2Value tower = vm.Get(a[0], "tower_");
                if (tower.IsObject())
                    if (auto it = buildingTags_.find(tower.o.get()); it != buildingTags_.end()) tag = it->second;
            }
            Log("select sortie: " + how + " job " + std::to_string(job) + " set " + std::to_string(set) + " tower " + tag);
            if (done) done(how, job, set, tag);
            return As2Value{};
        });
    }
    // D5B9D0 class-select data: disables_ 3x3 (set 2 disabled: no third class; unlock permissions are open), job_,
    // sets_, imageUrl_.
    // onCreate(protocol): the native fills the movie's own protocol object (its imageUrl_ etc. are read later from
    // there), so the fields go on the argument.
    Proxy(sel, "onCreate", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const As2Value o = !a.empty() && a[0].IsObject() ? a[0] : As2Value::Obj(vm.NewObject());
        std::vector<As2Value> rows;
        for (int i = 0; i < 3; ++i)
            rows.push_back(As2Value::Obj(vm.NewArray({As2Value::Bool(false), As2Value::Bool(false), As2Value::Bool(true)})));
        vm.Set(o, "disables_", As2Value::Obj(vm.NewArray(rows)));
        vm.Set(o, "job_", As2Value::Num(data_.job));
        vm.Set(o, "sets_", As2Value::Obj(vm.NewArray({As2Value::Num(0), As2Value::Num(0), As2Value::Num(0)})));
        vm.Set(o, "imageUrl_", As2Value::Str("img://job" + std::to_string(data_.job)));
        selected_ = o;
        return o;
    });
    Proxy(sel, "getStatus", [num](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return num(0); });
    // createModels(owner, callback): Prepare.onEntry passes Delegate(toExit) through createJobModel; the native loads
    // the class preview models, then calls back (the movie then posts Selected.Ready). Models are not rendered here
    // (renderModel / image providers are open): the callback runs on the next frame.
    auto later = [this](const char* what) {
        return [this, what](As2Vm&, const As2Value&, const std::vector<As2Value>& a) {
            for (const auto& v : a)
                if (v.IsObject() && v.o->function) pending_.push_back({what, v});
            return As2Value{};
        };
    };
    Proxy(sel, "createModels", later("Selected.createModels"));
    // setName(job, set): the class names TXSTN<job+1>000<set> (Warrior / Berserker, Cleric / Engineer, Mage / Zephyr);
    // the third set has no class in PlayerClassSetting (two styles per jobType): "" and disabled.
    Proxy(sel, "setName", [](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        if (a.size() < 2) return As2Value::Str("");
        const int job = int(vm.ToNumber(a[0])), set = int(vm.ToNumber(a[1]));
        if (job < 0 || job > 2 || set < 0 || set > 1) return As2Value::Str("");
        return As2Value::Str("$TXSTN" + std::to_string(job + 1) + "000" + std::to_string(set));
    });
    // renderModel(job, set, callback): the native renders the class model, then calls back; the movie's onRendered
    // loads the selection's imageUrl_ into the preview clip. The host renders and names the image; the callback runs
    // next frame (the native render is asynchronous).
    Proxy(sel, "renderModel", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        if (a.size() >= 2 && renderModel) {
            const std::string url = renderModel(int(vm.ToNumber(a[0])), int(vm.ToNumber(a[1])));
            if (!url.empty() && selected_.IsObject()) vm.Set(selected_, "imageUrl_", As2Value::Str(url));
        }
        for (const auto& v : a)
            if (v.IsObject() && v.o->function) pending_.push_back({"Selected.renderModel", v});
        return As2Value{};
    });
    for (const char* n : {"entry", "exit"})
        Proxy(sel, n, [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; });
    // D5A160 death data: murderer_, telop_ (TXHDT00001), imageUrl_.
    // murderer_ is a chara object (the movie's sample builds a Data.Others with tag_), telop_ the filled line.
    // onCreate(protocol): the native fills the movie's own protocol object (its imageUrl_ etc. are read later from
    // there), so the fields go on the argument.
    Proxy(death, "onCreate", [this](As2Vm& vm, const As2Value&, const std::vector<As2Value>& a) {
        const As2Value o = !a.empty() && a[0].IsObject() ? a[0] : As2Value::Obj(vm.NewObject());
        if (!data_.murderer.empty()) {
            const As2Value others = vm.Get(vm.Get(As2Value::Obj(vm.global()), "Data"), "Others");
            const As2Value m = vm.Construct(others, {});
            if (m.IsObject()) {
                vm.Set(m, "tag_", As2Value::Str(data_.murderer));
                vm.Set(o, "murderer_", m);
            }
        }
        vm.Set(o, "telop_", As2Value::Str(data_.telop));
        vm.Set(o, "imageUrl_", As2Value::Str("img://heropopup0"));
        return o;
    });
    Proxy(death, "createModel", later("Death.createModel"));
    for (const char* n : {"entry", "exit"})
        Proxy(death, n, [](As2Vm&, const As2Value&, const std::vector<As2Value>&) { return As2Value{}; });
}

void SelectScreen::Frame() {
    auto due = std::move(pending_);
    pending_.clear();
    for (const auto& [what, fn] : due) {
        Log(std::string("select callback ") + what);
        vm_.Call(fn, As2Value{}, {});
    }
}

void SelectScreen::Start(bool firstSortie) {
    const As2Value root = As2Value::Obj(vm_.ClipObject(player_.Root()));
    const As2Value core = vm_.Get(root, "core");
    const As2Value state = vm_.Get(As2Value::Obj(vm_.global()), "State");
    const As2Value ctor = vm_.Get(state, firstSortie ? "ToFirstSortie" : "ToRespown");
    if (!core.IsObject() || !ctor.IsObject()) {
        Log("select: core or state class missing");
        return;
    }
    vm_.CallMethod(core, "active", {});
    vm_.CallMethod(core, "process", {vm_.Construct(ctor, {As2Value::Bool(true)})});
    Log(std::string("select start ") + (firstSortie ? "State.ToFirstSortie" : "State.ToRespown"));
}

}  // namespace hw
