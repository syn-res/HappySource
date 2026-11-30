// Respawn / class select: the original UI_Select/Select.sgfx (root `core`) on the recovered host contract
// (docs/NATIVE_UI_REQUESTS_1_5.md section 5). The executable attaches native methods to AS2 namespace proxy objects
// the movie defines (D58DC0 registration):
//   Data.Core.proxy_                getTowerNum getCharaNum requestChara requestTower requestCastle nearBuilding
//   State.Protocol.Death.proxy_     onCreate entry exit createModel
//   State.Protocol.Selected.proxy_  onCreate entry exit getStatus setName createModels renderModel
//   State.Protocol.Core.proxy_      onCreate gameTime respownTime signboard changeDescription description
//                                   toPlayerInfoFromRespown toPlayerInfoFromViewList toSortie toTransport toGame
// and starts the movie's state machine with core.process(new State.ToFirstSortie(true)) (D42FB0) or
// State.ToRespown (D431D0). The movie's own wrappers call proxy_.method(owner, owner, args...) when the host method
// exists and fall back to built-in sample data otherwise; with _root.fromApp set, its debug mode is off.
// Recovered payloads: class-select data {disables_ (3x3 Boolean), job_, sets_ (3 Numbers), imageUrl_ "img://job%d"}
// (D5B9D0), death data {murderer_, telop_ (TXHDT00001), imageUrl_ "img://heropopup%d"} (D5A160); gameTime /
// respownTime / getStatus Numbers; signboard 0/1. Open (labelled where used): the full chara/tower payload, every
// status/permission meaning, image providers, the startup scheduler and the return-to-match protocol.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "as2.h"

namespace hw {

class SgfxPlayer;

struct SelectChara {
    std::string name;
    int team = 0;    // 0 friend, 1 enemy (the movie's Team.Friend / Team.Enemy)
    int job = 0;     // class index (0 warrior, 1 cleric, 2 mage as the movie's buttons order them)
    int level = 1;
    bool alive = true;
    bool self = false, bot = true;
    int kills = 0, deaths = 0, score = 0;
    float x = 0.5f, y = 0.5f;  // position on the stage map, 0..1
};

struct SelectTower {
    std::string tag;
    int team = 0;              // 0 friend, 1 enemy, 2 nobody (unbuilt)
    float x = 0.5f, y = 0.5f;  // position on the stage map, 0..1
    int number = 0;            // tower number
};

struct SelectData {
    // Seconds (units INFERRED; the producer is open). respownTime <= 0 makes the movie's state machine go straight
    // to State.Respown.Alive (back to the game), so the selection needs a positive value.
    double gameTime = 0, respawnTime = 0;
    std::vector<SelectChara> charas;       // index 0 = the player
    int job = 0;                           // the player's current class
    std::string murderer;                  // death screen: who defeated the player ("" on the first sortie)
    std::string telop;                     // death screen line: TXHDT00001 "Killed by [Player0GamerTag]..." filled
    std::vector<SelectTower> towers;       // every tower (team 2 = unbuilt)
    std::vector<SelectTower> castles;      // the two castles (team 0 / 1)
};

class SelectScreen {
public:
    SelectScreen(As2Vm& vm, SgfxPlayer& player) : vm_(vm), player_(player) {}
    void Bind(const SelectData& data);  // before the first frame: fromApp, proxies
    void Start(bool firstSortie);       // core.process(new State.ToFirstSortie / ToRespown(true))
    void Frame();                       // once per movie frame: deferred native callbacks (model loads)
    std::function<void(const std::string&)> log;
    // The player chose to go back into the match (toSortie / toGame / toTransport): the sortie object's job_ (0
    // warrior, 1 cleric, 2 mage types), set_ (0 base class, 1 the advanced one) and tower_ (the building's tag).
    std::function<void(const std::string& how, int job, int set, const std::string& tag)> done;
    // Live values the movie polls (respownTime / gameTime) and the roster, refreshed by the host every frame.
    void SetLive(double gameTime, double respawnTime) { data_.gameTime = gameTime, data_.respawnTime = respawnTime; }
    // renderModel(job, set): the host renders that class's preview and returns the image URL it is served under
    // (the movie then loadMovie()s the selection's imageUrl_); "" = no preview.
    std::function<std::string(int job, int set)> renderModel;

private:
    void Log(const std::string& s) { if (log) log(s); }
    void Proxy(const std::string& path, const std::string& name, As2Native fn);
    As2Value Chara(const As2Value& core, int index);
    As2Value Building(bool castle, int index);
    void SetPos(const As2Value& obj, float u, float v);
    As2Vm& vm_;
    SgfxPlayer& player_;
    SelectData data_;
    bool dumped_ = false;
    std::map<const As2Object*, std::string> buildingTags_;  // building objects handed to the movie -> tag
    As2Value selected_;  // the class-select data object (Selected.onCreate), whose imageUrl_ the movie loads
    std::vector<std::pair<const char*, As2Value>> pending_;  // callbacks due next frame
};

}  // namespace hw
