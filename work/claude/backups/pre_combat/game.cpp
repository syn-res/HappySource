#include "game.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <regex>
#include <stdexcept>

#include "dds.h"
#include "json.h"
#include "rrm.h"
#include "ui.h"

using namespace DirectX;

namespace hw {
namespace {

constexpr float kDeg = 3.14159265f / 180.0f;

// Values not present in the data are marked; see docs/GAMEPLAY_RESEARCH.md.
constexpr float kRebirthTime = 8;              // sq_test_game_config.nut "RebirthTimer" default
constexpr float kCastleSpawnDistance = 1215;   // tutorial force-respawn point vs White castle monument (sligB)
constexpr float kTowerSpawnDistance = 400;     // ESTIMATE: tower model radius ~300 + margin
constexpr float kTowerInteractRadius = 450;    // ESTIMATE
constexpr float kTowerBuildPoints = 3000;      // PLACEHOLDER: value lives in the packed exe/server (30 s at 100)
constexpr float kMoveSpeedToWorld = 420.0f / 8.5f;  // PLACEHOLDER: keeps the earlier 420 estimate (unverified)
constexpr float kGravity = 1800;               // ESTIMATE (only falls; the original has no jump)
constexpr float kAppearDelay = 4, kAppearFrames = 15;  // appear_respawn: scale (0,1.25,0) -> 1 after frame 4
constexpr float kRadius = 22, kStepHeight = 28, kHeight = 110;  // ESTIMATE: capsule

using TextureLookup = std::function<const BresEntry*(const std::string& ddsName)>;

// Material textures from the model's own container, then the optional shared lookup (e.g. gall01.bres).
std::vector<const DdsImage*> TexturesFor(const Model& m, const Bres& bres, std::vector<std::unique_ptr<DdsImage>>& keep,
                                         const TextureLookup& shared = {}) {
    std::vector<const DdsImage*> out;
    for (const auto& mat : m.materials) {
        std::string stem = mat.texture.substr(0, mat.texture.find_last_of('.'));
        const BresEntry* e = stem.empty() ? nullptr : bres.Find(stem + ".dds");
        if (!e && !stem.empty() && shared) e = shared(stem + ".dds");
        if (!e) {
            out.push_back(nullptr);
            continue;
        }
        keep.push_back(std::make_unique<DdsImage>(ParseDds(e->data)));
        out.push_back(keep.back().get());
    }
    return out;
}

const Clip* FindClip(const std::vector<Clip>& clips, const std::string& name) {
    for (const auto& c : clips)
        if (c.name == name) return &c;
    return nullptr;
}

const char* TeamName(Team t) { return t == Team::White ? "White" : t == Team::Black ? "Black" : "neutral"; }

// Initial gimmick colours from stage_setting.nut, settingID 0 (interim until the Squirrel VM runs it).
// Gimmicks set to RULE_BUILDING_STATE_COMPLETE in stage_setting.nut GimmickSetting case 0 (interim, as above).
std::vector<std::string> ScriptCompleteBuilds(const Bres& stage) {
    std::vector<std::string> out;
    const BresEntry* e = stage.Find("stage_setting.nut");
    if (!e) return out;
    std::string text(e->data.begin(), e->data.end());
    size_t start = text.find("function GimmickSetting");
    start = start == std::string::npos ? start : text.find("case 0:", start);
    size_t end = start == std::string::npos ? start : text.find("break;", start);
    if (start == std::string::npos || end == std::string::npos) return out;
    std::string block = text.substr(start, end - start);
    std::regex line(R"(^\s*SetGimmickBuild\(\s*\"([^\"]+)\"\s*,\s*RULE_BUILDING_STATE_COMPLETE\s*\))", std::regex::multiline);
    for (std::sregex_iterator it(block.begin(), block.end(), line), last; it != last; ++it) out.push_back((*it)[1]);
    return out;
}

std::map<std::string, Team> ScriptColours(const Bres& stage) {
    std::map<std::string, Team> out;
    const BresEntry* e = stage.Find("stage_setting.nut");
    if (!e) return out;
    std::string text(e->data.begin(), e->data.end());
    size_t start = text.find("function GimmickSetting");
    if (start == std::string::npos) return out;
    start = text.find("case 0:", start);
    size_t end = start == std::string::npos ? start : text.find("break;", start);
    if (start == std::string::npos || end == std::string::npos) return out;
    std::string block = text.substr(start, end - start);
    std::regex line(R"(^\s*SetGimmickColor\(\s*\"([^\"]+)\"\s*,\s*POWER_COLOR_(WHITE|BLACK|UNKNOWN)\s*\))",
                    std::regex::multiline);
    for (std::sregex_iterator it(block.begin(), block.end(), line), last; it != last; ++it)
        out[(*it)[1]] = (*it)[2] == "WHITE" ? Team::White : (*it)[2] == "BLACK" ? Team::Black : Team::None;
    return out;
}

// Head texture (greyscale) x skin colour, then eye and mouth decals over it (all premultiplied BGRA).
// ESTIMATE: SKIN_COLOR_00's value is not in the data (likely in the exe); a light skin tone is used.
DdsImage ComposeFace(const DdsImage& head, const DdsImage& eye, const DdsImage& mouth) {
    const float skin[3] = {1.0f, 0.86f, 0.74f};  // R, G, B
    const uint32_t w = std::max({head.width, eye.width, mouth.width}), h = std::max({head.height, eye.height, mouth.height});
    DdsImage out;
    out.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    out.width = w;
    out.height = h;
    out.mips.push_back({w, h, w * 4, 0});
    out.pixels.assign(size_t{w} * h * 4, 0);
    auto sample = [](const DdsImage& img, uint32_t x, uint32_t y, uint32_t w, uint32_t h) -> const uint8_t* {
        if (img.pixels.empty()) return nullptr;
        uint32_t sx = x * img.width / w, sy = y * img.height / h;
        return &img.pixels[(size_t{sy} * img.width + sx) * 4];
    };
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* d = &out.pixels[(size_t{y} * w + x) * 4];
            if (const uint8_t* s = sample(head, x, y, w, h)) {
                for (int c = 0; c < 3; ++c) d[c] = uint8_t(std::min(255.0f, s[c] * skin[2 - c]));  // BGR order
                d[3] = s[3];
            }
            for (const DdsImage* decal : {&eye, &mouth})
                if (const uint8_t* s = sample(*decal, x, y, w, h)) {
                    const float inv = 1.0f - s[3] / 255.0f;  // premultiplied "over"
                    for (int c = 0; c < 4; ++c) d[c] = uint8_t(std::min(255.0f, s[c] + d[c] * inv));
                }
        }
    return out;
}

float WrapAngle(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

}  // namespace

void Game::Init(Renderer& renderer, const Bres& stage, const std::string& stageName,
                const std::filesystem::path& dataDir, const PlayOptions& options) {
    renderer_ = &renderer;
    team_ = options.team;
    for (const auto& e : stage.entries) {
        std::string n = Lower(e.name);
        if (n.size() > 4 && n.ends_with(".ccp") && n.find("_chit") != std::string::npos) collision_.AddCcp(e.data);
        if (n == "navi000.spd") nav_.Load(e.data);
    }
    collision_.Build();
    if (!collision_.TriangleCount()) throw std::runtime_error("stage has no _Chit collision");

    // Player parameters from the game's own tables.
    Json basic = LoadJson(dataDir / "json" / "player" / "PlayerBasicParam.json")["JsonPlayerParam"]["basicParam_"]["normal"];
    turnSpeed_ = float(basic["turnSpeed_"].Number(turnSpeed_));
    fallDieY_ = float(basic["fallDieY_"].Number(fallDieY_));
    fallDistance_ = float(basic["fallDistance_"].Number(fallDistance_));
    Json job = LoadJson(dataDir / "json" / "player" / "PlayerJobParam.json")["JsonPlayerParam"]["warriorParam_"]["Lvl1"];
    moveSpeed_ = float(job["MoveSpeed"].Number(moveSpeed_));
    constructSpeed_ = float(job["ConstructSpeed"].Number(constructSpeed_));
    strings_.Load(dataDir, "en");

    LoadMonuments(stage, stageName, dataDir);
    LoadStartBarriers(stageName, dataDir);
    LoadStageGimmicks(stage, stageName, dataDir);
    countdown_ = options.startCountdown;
    if (countdown_ <= 0) StartMatch();
    for (int n : options.ownTowers)
        for (auto& m : monuments_)
            if (!m.castle && m.number == n) m.owner = team_;
    RefreshMonumentVisibility();

    // Character from the class's default profile (PlayerClassSetting styleProfile_) and its items
    // (ItemSeedParam DataID_<team>_<sex>): skinned body, rigid head base, hair, helmet, weapon, shield.
    Json profile = LoadJson(dataDir / "json" / "player" / "PlayerClassSetting.json")["JsonPlayerParam"]["styleProfile_"]["Warrior"];
    Json items = LoadJson(dataDir / "json" / "item" / "ItemSeedParam.json")["JsonItemParam"]["itemSeedParam_"];
    const bool male = profile["SexType"].String() != "FEMALE";
    const std::string dataKey = std::string("DataID_") + (team_ == Team::White ? "White" : "Black") + (male ? "_Man" : "_Women");
    auto itemData = [&](const char* slot) {
        std::string id = items[profile[slot].String()][dataKey].String();
        if (id.empty()) throw std::runtime_error(std::string("no model for ") + slot);
        return id;
    };
    auto numberOf = [](const std::string& s) { return std::stoi(s.substr(s.find_last_of('_') + 1)); };
    char hair[16], eye[16], mouth[16];
    std::snprintf(hair, sizeof(hair), "chea%03d", numberOf(profile["HairType"].String()));
    std::snprintf(eye, sizeof(eye), "ceye%03d", numberOf(profile["EyeType"].String()));
    std::snprintf(mouth, sizeof(mouth), "cmou%03d", numberOf(profile["MouthType"].String()));
    std::vector<std::unique_ptr<DdsImage>> keep;
    std::map<std::string, Bres> containers;
    auto container = [&](const std::string& id) -> Bres& {
        // cmet/chat/cful items live in cful.bres; ceye/cmou textures with the head bases in cmon.bres.
        std::string pre = id.substr(0, 4);
        std::string file = pre == "cmet" || pre == "chat" ? "cful" : pre == "ceye" || pre == "cmou" ? "cmon" : pre;
        auto it = containers.find(file);
        if (it == containers.end()) it = containers.emplace(file, LoadBres(dataDir / "character" / (file + ".bres"))).first;
        return it->second;
    };
    // An item ID names its texture; the model is the same ID with the last digit 0 (cmet011 -> cmet010.rrm).
    auto part = [&](const std::string& id, Model& model, Bytes& raw) -> std::vector<const DdsImage*> {
        Bres& b = container(id);
        const BresEntry* e = b.Find(id.substr(0, id.size() - 1) + "0.rrm");
        const BresEntry* tex = b.Find(id + ".dds");
        if (!e || !tex) throw std::runtime_error("character part missing: " + id);
        raw = e->data;
        model = ParseRrm(raw);
        keep.push_back(std::make_unique<DdsImage>(ParseDds(tex->data)));
        return std::vector<const DdsImage*>(model.materials.size(), keep.back().get());
    };
    Bytes bodyRaw;
    auto bodyTex = part(itemData("EquipBody"), body_, bodyRaw);
    skinner_ = std::make_unique<Skinner>(body_, bodyRaw);
    if (!skinner_->Valid()) throw std::runtime_error("body is not skinned");
    bodyMesh_ = renderer.AddModel(body_, bodyTex);

    // Head base: cmon000 (male) / cmon100 (female). Its greyscale texture is tinted by the skin colour and
    // overlaid with the eye and mouth decals in the same UV space.
    {
        const std::string base = male ? "cmon000" : "cmon100";
        Model head;
        Bytes raw;
        part(base, head, raw);
        Bres& faces = container("cmon");
        const BresEntry* eyeTex = faces.Find(std::string(eye) + ".dds");
        const BresEntry* mouthTex = faces.Find(std::string(mouth) + ".dds");
        DdsImage face = ComposeFace(DecodeToBgra(*keep.back()), eyeTex ? DecodeToBgra(ParseDds(eyeTex->data)) : DdsImage{},
                                    mouthTex ? DecodeToBgra(ParseDds(mouthTex->data)) : DdsImage{});
        keep.push_back(std::make_unique<DdsImage>(std::move(face)));
        parts_.push_back({renderer.AddModel(head, std::vector<const DdsImage*>(head.materials.size(), keep.back().get())),
                          skinner_->JointIndex("Head")});
    }
    const struct { std::string id; const char* joint; } attach[] = {
        {hair, "Head"},
        {itemData("EquipHead"), "Head"},
        {itemData("EquipWeapon"), "RightWeapon"},
        {itemData("EquipShield"), "LeftWeapon"},
    };
    for (const auto& a : attach) {
        Model m;
        Bytes raw;
        auto tex = part(a.id, m, raw);
        int joint = skinner_->JointIndex(a.joint);
        if (joint < 0) throw std::runtime_error(std::string("missing joint ") + a.joint);
        parts_.push_back({renderer.AddModel(m, tex), joint});
    }
    std::printf("play: warrior profile %s, body %s, head %s, hair %s, eyes %s, mouth %s, weapon %s, shield %s\n",
                male ? "male" : "female", itemData("EquipBody").c_str(), itemData("EquipHead").c_str(), hair, eye, mouth,
                itemData("EquipWeapon").c_str(), itemData("EquipShield").c_str());

    Bres motion = LoadBres(dataDir / "motion" / "player.bres");
    for (const auto& e : motion.entries) {
        if (Lower(std::filesystem::path(e.name).extension().string()) != ".rra") continue;
        clips_.push_back(ParseClip(e.data));
        clips_.back().name = e.name;
    }
    run_ = FindClip(clips_, "Wrr00Run.rra");
    wait_ = FindClip(clips_, "Wrr00Wait.rra");
    build_ = FindClip(clips_, "Sha00GimmickMake.rra");  // manufacture_monument action
    if (!run_ || !wait_) throw std::runtime_error("warrior run/wait clips not found");
    current_ = wait_;

    // Match start: inside the team castle (tutorial scr_PlayerSetForceRespawnPosition).
    auto opts = RespawnOptions();
    if (opts.empty()) throw std::runtime_error("no castle for the player's team");
    Spawn(*opts.front());
    std::printf("play: %zu collision triangles, %zu navmesh triangles, team %s, spawn (%.0f, %.0f, %.0f) at %s\n",
                collision_.TriangleCount(), nav_.TriangleCount(), TeamName(team_), pos_.x, pos_.y, pos_.z,
                lastSpawnTag_.c_str());
    std::printf("%s", Describe().c_str());
}

void Game::LoadMonuments(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir) {
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    const Json& arrange = table["JsonStageSetTable"]["gimmickArrangeParam_"];
    Json models = LoadJson(dataDir / "json" / "gimmick" / "GimmickModelParam.json")["JsonGimmickParam"]["modelParams_"];
    auto colours = ScriptColours(stage);
    std::vector<std::unique_ptr<DdsImage>> keep;
    for (const auto& [tag, g] : arrange.Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (type != "CastleMonument" && type != "FieldMonument") continue;
        Monument m;
        m.tag = tag;
        m.castle = type == "CastleMonument";
        m.number = int(g["param0_"].Number());
        m.pos = {float(g["transX_"].Number()), float(g["transY_"].Number()), float(g["transZ_"].Number())};
        m.rotY = float(g["rotY_"].Number());
        m.dirMin = float(g["param1_"].Number());
        m.dirMax = float(g["param2_"].Number());
        auto c = colours.find(tag);
        m.owner = c != colours.end() ? c->second : Team::None;
        const XMMATRIX world = XMMatrixRotationY(m.rotY * kDeg) * XMMatrixTranslation(m.pos.x, m.pos.y, m.pos.z);
        for (int i = 0; i < 2; ++i) {
            std::string name = models[type]["modelName" + std::to_string(i) + "_"].String();
            Bres b = LoadBres(dataDir / "gimmick" / (name + ".bres"));
            const BresEntry* e = b.Find(name + ".rrm");
            if (!e) throw std::runtime_error("monument model missing: " + name);
            Model model = ParseRrm(e->data);
            m.mesh[i] = renderer_->AddModel(model, TexturesFor(model, b, keep));
            renderer_->SetMeshWorld(m.mesh[i], world);
        }
        monuments_.push_back(m);
    }
    if (monuments_.empty()) throw std::runtime_error("stage gimmick table has no monuments");
}

void Game::LoadStartBarriers(const std::string& stageName, const std::filesystem::path& dataDir) {
    // KeepOut / KeepOutChit gimmicks (start_00x) seal the castles until the match starts
    // (gimmick_keep_out "start" shows the gbar01 barricade and enables chit#0; "break"/"disable_chit" remove it).
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    Bres gbar = LoadBres(dataDir / "gimmick" / "gbar01.bres");
    const BresEntry* model = gbar.Find("gbar01.rrm");
    const BresEntry* chit = gbar.Find("gbar01_Chit.ccp");          // KeepOut: barricade (inferred; no collisionName_)
    const BresEntry* fort = gbar.Find("fortstart_chit.ccp");       // KeepOutChit: GimmickModelParam collisionName0_
    if (!model || !chit || !fort) throw std::runtime_error("gbar01.bres is missing a barrier asset");
    Model barricade = ParseRrm(model->data);
    std::vector<std::unique_ptr<DdsImage>> keep;
    for (const auto& [tag, g] : table["JsonStageSetTable"]["gimmickArrangeParam_"].Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (type != "KeepOut" && type != "KeepOutChit") continue;
        const XMMATRIX world = XMMatrixRotationY(float(g["rotY_"].Number()) * kDeg) *
                               XMMatrixTranslation(float(g["transX_"].Number()), float(g["transY_"].Number()),
                                                   float(g["transZ_"].Number()));
        barriers_.AddCcp(type == "KeepOutChit" ? fort->data : chit->data, world);
        size_t mesh = renderer_->AddModel(barricade, TexturesFor(barricade, gbar, keep));
        renderer_->SetMeshWorld(mesh, world);
        barrierMeshes_.push_back(mesh);
    }
    barriers_.Build();
    std::printf("play: %zu start barriers (%zu collision triangles)\n", barrierMeshes_.size(), barriers_.TriangleCount());
}

void Game::LoadStageGimmicks(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir) {
    // Every other placement in <stage>_stage_gimmick.json, with its model from GimmickModelParam:
    //  - buildable types (complete / broken / materials models: Ballista, Cannon, Ladder, BatteringRam) show the
    //    complete model if stage_setting.nut marks them COMPLETE, otherwise the materials pile (PutMaterials);
    //    collisionName1_ is the complete model's, collisionName0_ the materials pile's;
    //  - other types show model 0 with collisionName0_; entries with firstModelName_ show that model.
    // Not yet: gimmick animations (gates, bridges, flags) and behaviour. Gate collision follows the door bone in
    // the original, so gates are drawn without collision for now.
    Json table = LoadJson(dataDir / "json" / "stage" / (stageName + "_stage_gimmick.json"));
    Json params = LoadJson(dataDir / "json" / "gimmick" / "GimmickModelParam.json")["JsonGimmickParam"]["modelParams_"];
    const auto complete = ScriptCompleteBuilds(stage);
    std::map<std::string, Bres> bres;
    auto container = [&](const std::string& name) -> Bres* {
        auto it = bres.find(Lower(name));
        if (it != bres.end()) return &it->second;
        std::filesystem::path p = dataDir / "gimmick" / (name + ".bres");
        if (!std::filesystem::exists(p)) return nullptr;
        return &bres.emplace(Lower(name), LoadBres(p)).first->second;
    };
    // Shared gimmick textures: the stage's own BRES, its gStageGimmickFileList (stage_setting.nut, e.g.
    // gall01.bres holds gcat.dds for cannons and ballistas), then, on a miss, every Data/gimmick container.
    std::vector<std::string> sharedFiles;
    if (const BresEntry* nut = stage.Find("stage_setting.nut")) {
        std::string text(nut->data.begin(), nut->data.end());
        size_t list = text.find("gStageGimmickFileList");
        size_t end = list == std::string::npos ? list : text.find("]", list);
        if (list != std::string::npos && end != std::string::npos) {
            std::regex item(R"(^\s*\"([A-Za-z0-9_]+)\.bres\")", std::regex::multiline);  // skips //-commented lines
            std::string block = text.substr(list, end - list);
            for (std::sregex_iterator it(block.begin(), block.end(), item), last; it != last; ++it) sharedFiles.push_back((*it)[1]);
        }
    }
    std::map<std::string, std::pair<const Bres*, const BresEntry*>> textureIndex;
    bool indexedAll = false;
    TextureLookup shared = [&](const std::string& dds) -> const BresEntry* {
        if (const BresEntry* e = stage.Find(dds)) return e;
        for (const auto& f : sharedFiles)
            if (Bres* sb = container(f))
                if (const BresEntry* e = sb->Find(dds)) return e;
        if (!indexedAll) {
            indexedAll = true;
            for (const auto& p : std::filesystem::directory_iterator(dataDir / "gimmick")) {
                if (p.path().extension() != ".bres") continue;
                Bres* gb = container(p.path().stem().string());
                for (const auto& e : gb->entries)
                    if (Lower(std::filesystem::path(e.name).extension().string()) == ".dds")
                        textureIndex.emplace(Lower(e.name), std::make_pair(gb, &e));
            }
        }
        auto it = textureIndex.find(Lower(dds));
        if (it != textureIndex.end()) return it->second.second;
        // Stage textures borrowed across stages carry the stage code (sforA bone bridges use sdar_bone_col_*.dds).
        const std::string low = Lower(dds);
        if (low.size() > 5 && low[0] == 's' && low[4] == '_') {
            for (const auto& p : std::filesystem::directory_iterator(dataDir / "stage" / "mini")) {
                std::string stem = Lower(p.path().stem().string());
                if (stem.size() != 5 || stem.compare(0, 4, low, 0, 4) != 0) continue;
                auto sit = bres.find("stage:" + stem);
                if (sit == bres.end()) sit = bres.emplace("stage:" + stem, LoadBres(p.path())).first;
                if (const BresEntry* e = sit->second.Find(dds)) return e;
            }
        }
        return nullptr;
    };
    std::vector<std::unique_ptr<DdsImage>> keep;
    size_t shown = 0, withCollision = 0, untextured = 0;
    const std::string skip[] = {"CastleMonument", "FieldMonument", "KeepOut", "KeepOutChit", "RaftHarbor"};
    for (const auto& [tag, g] : table["JsonStageSetTable"]["gimmickArrangeParam_"].Members()) {
        const std::string& type = g["gimmickType_"].String();
        if (std::find(std::begin(skip), std::end(skip), type) != std::end(skip)) continue;
        const Json& p = params[type];
        std::string modelName, collisionName;
        if (type.empty()) {
            modelName = g["firstModelName_"].String();
        } else if (!p["modelName2_"].String().empty()) {  // buildable: complete, broken, materials
            bool done = std::find(complete.begin(), complete.end(), tag) != complete.end();
            modelName = p[done ? "modelName0_" : "modelName2_"].String();
            collisionName = p[done ? "collisionName1_" : "collisionName0_"].String();
        } else {
            modelName = p["modelName0_"].String();
            if (p["prototypeName_"].String() != "CastleGate") collisionName = p["collisionName0_"].String();
        }
        if (modelName.empty()) continue;
        Bres* b = container(modelName);
        const BresEntry* model = b ? b->Find(modelName + ".rrm") : nullptr;
        if (!model) {
            std::printf("  gimmick %s: model %s not found\n", tag.c_str(), modelName.c_str());
            continue;
        }
        const XMMATRIX world = XMMatrixRotationY(float(g["rotY_"].Number()) * kDeg) *
                               XMMatrixTranslation(float(g["transX_"].Number()), float(g["transY_"].Number()),
                                                   float(g["transZ_"].Number()));
        Model m = ParseRrm(model->data);
        auto textures = TexturesFor(m, *b, keep, shared);
        for (size_t i = 0; i < textures.size(); ++i)
            if (!textures[i] && !m.materials[i].texture.empty()) {
                ++untextured;
                std::printf("  gimmick %s: texture %s not found\n", tag.c_str(), m.materials[i].texture.c_str());
            }
        size_t mesh = renderer_->AddModel(m, textures);
        renderer_->SetMeshWorld(mesh, world);
        ++shown;
        if (p["prototypeName_"].String() == "CastleGate") {
            auto gate = std::make_unique<Gate>();
            gate->team = type == "CastleGateWhite" ? Team::White : Team::Black;
            gate->mesh = mesh;
            gate->skin = std::make_unique<Skinner>(m, model->data);
            const BresEntry* clip = b->Find(modelName + "_000_open.rra");
            const BresEntry* chit = b->Find(p["collisionName0_"].String());
            if (!chit) {  // ggat02 shares ggat01_chit.ccp
                Bres* white = container("ggat01");
                chit = white ? white->Find(p["collisionName0_"].String()) : nullptr;
            }
            if (gate->skin->Valid() && clip && chit) {
                gate->clip = ParseClip(clip->data);
                gate->chit = chit->data;
                XMStoreFloat4x4(&gate->world, world);
                gate->pos = {float(g["transX_"].Number()), float(g["transY_"].Number()), float(g["transZ_"].Number())};
                gates_.push_back(std::move(gate));
            }
            continue;
        }
        if (!collisionName.empty()) {
            // The collision file sits in one of the type's model containers (e.g. gbal01m_chit.ccp in gbal01m.bres).
            for (int i = 0; i < 3; ++i) {
                Bres* cb = container(p["modelName" + std::to_string(i) + "_"].String());
                const BresEntry* ce = cb ? cb->Find(collisionName) : nullptr;
                if (!ce) continue;
                collision_.AddCcp(ce->data, world);
                ++withCollision;
                break;
            }
        }
    }
    collision_.Build();
    std::printf("play: %zu stage gimmicks drawn, %zu with collision, %zu built by the stage script, %zu gates, "
                "%zu untextured materials\n", shown, withCollision, complete.size(), gates_.size(), untextured);
    UpdateGates(0);  // initial closed pose and door collision
}

void Game::UpdateGates(float dt) {
    // gimmick_castle_gate "open" is triggered by Trap areas around the gate; their size is not in the data.
    constexpr float kGateOpenRadius = 1200;  // ESTIMATE: an ally this close opens the gate
    for (auto& g : gates_) {
        const bool ally = g->team == team_ && state_ != State::Dead &&
                          std::hypot(pos_.x - g->pos.x, pos_.z - g->pos.z) < kGateOpenRadius;
        const float last = float(std::max(1u, g->clip.frames) - 1);
        float target = ally ? last : 0.0f;
        float next = g->frame + std::clamp(target - g->frame, -dt * 30.0f, dt * 30.0f);
        if (next == g->frame && g->lift >= 0) continue;
        g->frame = next;
        std::vector<float> pos, nrm;
        std::vector<XMFLOAT4X4> joints;
        g->skin->Pose(&g->clip, std::min(g->frame, last - 0.001f), pos, nrm, &joints);
        renderer_->UpdateVertices(g->mesh, pos, nrm);
        const float lift = joints.empty() ? 0.0f : joints[0]._42;  // null1 translation (model space)
        if (std::fabs(lift - g->lift) > 1) {  // move the door collision with the door
            g->lift = lift;
            g->collision.Clear();
            g->collision.AddCcp(g->chit, XMMatrixTranslation(0, lift, 0) * XMLoadFloat4x4(&g->world));
            g->collision.Build();
        }
    }
}

void Game::StartMatch() {
    matchStarted_ = true;
    for (size_t mesh : barrierMeshes_) renderer_->SetMeshVisible(mesh, false);  // "break" ends invisible
    barriers_.Clear();
    std::printf("play: match started, start barriers removed\n");
}

void Game::RefreshMonumentVisibility() {
    // buildFieldMonument hides both models: an unbuilt (neutral) tower shows neither.
    for (const auto& m : monuments_) {
        renderer_->SetMeshVisible(m.mesh[0], m.owner == Team::Black);
        renderer_->SetMeshVisible(m.mesh[1], m.owner == Team::White);
    }
}

std::vector<const Game::Monument*> Game::RespawnOptions() const {
    // Own castle first, then towers the team has built, by tower number.
    std::vector<const Monument*> out;
    for (const auto& m : monuments_)
        if (m.castle && m.owner == team_) out.push_back(&m);
    std::vector<const Monument*> towers;
    for (const auto& m : monuments_)
        if (!m.castle && m.owner == team_) towers.push_back(&m);
    std::sort(towers.begin(), towers.end(), [](auto* a, auto* b) { return a->number < b->number; });
    out.insert(out.end(), towers.begin(), towers.end());
    return out;
}

bool Game::SpawnPoint(const Monument& m, XMFLOAT3& pos, float& yawDeg) const {
    auto tryAt = [&](float angleDeg, float dist) {
        float x = m.pos.x + std::sin(angleDeg * kDeg) * dist, z = m.pos.z + std::cos(angleDeg * kDeg) * dist, y;
        if (!collision_.GroundY(x, z, m.pos.y + 600, y) || std::fabs(y - m.pos.y) > 600) return false;
        XMFLOAT3 p = collision_.Slide({x, y, z}, kRadius, kStepHeight, kHeight);
        if (std::fabs(p.x - x) + std::fabs(p.z - z) > 1) return false;
        pos = p;
        yawDeg = angleDeg;
        return true;
    };
    if (m.castle) {
        // In front of the castle monument along its facing, as in the tutorial.
        if (tryAt(m.rotY, kCastleSpawnDistance)) return true;
    }
    // Directions within the monument's param1_..param2_ range, centre first.
    const float mid = 0.5f * (m.dirMin + m.dirMax);
    const float dists[] = {m.castle ? kCastleSpawnDistance : kTowerSpawnDistance, kTowerSpawnDistance + 150,
                           kTowerSpawnDistance + 300};
    for (float d : dists)
        for (int k = 0; k <= 8; ++k) {
            float off = (k + 1) / 2 * ((m.dirMax - m.dirMin) / 8.0f) * (k % 2 ? 1 : -1);
            if (tryAt(mid + off, d)) return true;
        }
    XMFLOAT3 p;
    if (collision_.FindSpawn(m.pos.x, m.pos.z, 3000, p)) {
        pos = p;
        yawDeg = mid;
        return true;
    }
    return false;
}

void Game::Spawn(const Monument& m) {
    float yaw = 0;
    lastSpawnTag_ = m.tag;
    if (!SpawnPoint(m, pos_, yaw)) {
        // Special-mode maps (scolA, sdemA, sspcA) place their castles off the map; their spawns are
        // scripted. Until the Squirrel VM runs those scripts, use open ground near the centre.
        if (!collision_.FindSpawn(0, 0, 40000, pos_)) throw std::runtime_error("no walkable spawn point");
        std::printf("play: %s has no ground nearby (special-mode map); centre fallback spawn\n", m.tag.c_str());
        lastSpawnTag_ += " (fallback)";
    }
    heading_ = yaw * kDeg;
    vel_ = {};
    onGround_ = true;
    state_ = State::Appearing;
    stateTime_ = 0;
    for (size_t mesh : {bodyMesh_}) renderer_->SetMeshVisible(mesh, true);
    for (const auto& p : parts_) renderer_->SetMeshVisible(p.mesh, true);
}

void Game::Die() {
    state_ = State::Dead;
    respawnTimer_ = kRebirthTime;
    building_ = false;
    renderer_->SetMeshVisible(bodyMesh_, false);
    for (const auto& p : parts_) renderer_->SetMeshVisible(p.mesh, false);
    auto opts = RespawnOptions();
    respawnChoice_ = 0;
    for (size_t i = 0; i < opts.size(); ++i)
        if (opts[i]->tag == lastSpawnTag_) respawnChoice_ = i;
}

bool Game::DebugPlaceAtTower(int number) {
    for (const auto& m : monuments_) {
        if (m.castle || m.number != number) continue;
        Spawn(m);
        return true;
    }
    return false;
}

Game::Monument* Game::NearestTower(float maxDist) {
    Monument* best = nullptr;
    float bestD = maxDist;
    for (auto& m : monuments_) {
        if (m.castle) continue;
        float d = std::hypot(m.pos.x - pos_.x, m.pos.z - pos_.z);
        if (d < bestD) best = &m, bestD = d;
    }
    return best;
}

void Game::Update(float dt, const PlayInput& in, Camera& camera) {
    dt = std::min(dt, 0.05f);
    stateTime_ += dt;
    camera.follow = true;
    if (!matchStarted_) {
        countdown_ -= dt;
        if (countdown_ <= 0) StartMatch();
    }
    UpdateGates(dt);

    if (state_ == State::Dead) {
        auto opts = RespawnOptions();
        if (in.cycleRespawn && !opts.empty()) respawnChoice_ = (respawnChoice_ + 1) % opts.size();
        if (in.selectRespawn >= 0 && size_t(in.selectRespawn) < opts.size()) respawnChoice_ = in.selectRespawn;
        respawnChoice_ = std::min(respawnChoice_, opts.empty() ? 0 : opts.size() - 1);
        respawnTimer_ -= dt;
        XMFLOAT3 at;
        float yaw;
        if (!opts.empty() && SpawnPoint(*opts[respawnChoice_], at, yaw)) {  // show where the player will appear
            camera.target[0] = at.x;
            camera.target[1] = at.y + 70;
            camera.target[2] = at.z;
        }
        if (respawnTimer_ <= 0 && !opts.empty()) Spawn(*opts[respawnChoice_]);
        return;
    }

    // Movement: camera-relative; facing turns at turnSpeed_ (deg/s, PlayerBasicParam).
    const float fx = -std::sin(camera.yaw), fz = std::cos(camera.yaw);
    float mx = in.moveZ * fx + in.moveX * fz, mz = in.moveZ * fz - in.moveX * fx;
    const float len = std::sqrt(mx * mx + mz * mz);
    if (len > 1) mx /= len, mz /= len;
    building_ = false;
    Monument* tower = NearestTower(kTowerInteractRadius);
    if (in.gimmick && tower && onGround_ && tower->owner != team_) building_ = true;  // build or destroy
    const float speed = building_ ? 0.0f : moveSpeed_ * kMoveSpeedToWorld;
    vel_.x = mx * speed;
    vel_.z = mz * speed;
    float targetHeading = building_ ? std::atan2(tower->pos.x - pos_.x, tower->pos.z - pos_.z)
                                    : (len > 0.1f ? std::atan2(mx, mz) : heading_);
    float diff = WrapAngle(targetHeading - heading_), step = turnSpeed_ * kDeg * dt;
    heading_ = WrapAngle(heading_ + std::clamp(diff, -step, step));
    vel_.y -= kGravity * dt;

    XMFLOAT3 next = {pos_.x + vel_.x * dt, pos_.y + vel_.y * dt, pos_.z + vel_.z * dt};
    next = collision_.Slide(next, kRadius, kStepHeight, kHeight);
    if (!matchStarted_) next = barriers_.Slide(next, kRadius, kStepHeight, kHeight);  // start barriers
    for (const auto& g : gates_) next = g->collision.Slide(next, kRadius, kStepHeight, kHeight);  // closed doors
    float ground;
    const bool hasGround = collision_.GroundY(next.x, next.z, next.y + kStepHeight, ground);
    // Drops up to fallDistance_ are walked down; larger ones become a fall.
    if (hasGround && vel_.y <= 0 && next.y <= ground + (onGround_ ? fallDistance_ : 0.0f)) {
        next.y = ground;
        vel_.y = 0;
        onGround_ = true;
    } else {
        onGround_ = false;
    }
    pos_ = next;

    if (building_) {
        tower->progress += constructSpeed_ * dt;
        if (tower->progress >= kTowerBuildPoints) {
            tower->owner = tower->owner == Team::None ? team_ : Team::None;  // enemy towers are destroyed
            tower->progress = 0;
            building_ = false;
            RefreshMonumentVisibility();
            std::printf("tower %d is now %s\n", tower->number, TeamName(tower->owner));
        }
    }

    if (state_ == State::Appearing && stateTime_ * 30 >= kAppearDelay + kAppearFrames) state_ = State::Alive;
    const Clip* want = building_ && build_ ? build_ : (len > 0.1f && speed > 0 ? run_ : wait_);
    if (want != current_) {
        current_ = want;
        frame_ = 0;
    }
    frame_ += dt * 30.0f;
    PoseCharacter();
    if (in.debugDie || pos_.y < fallDieY_) Die();

    camera.target[0] = pos_.x;
    camera.target[1] = pos_.y + 70;
    camera.target[2] = pos_.z;
}

void Game::PoseCharacter() {
    skinner_->Pose(current_, frame_, skinPos_, skinNrm_, &joints_);
    renderer_->UpdateVertices(bodyMesh_, skinPos_, skinNrm_);
    // appear_respawn: invisible until frame 4, then scale (0, 1.25, 0) -> (1, 1, 1) over 15 frames.
    float sx = 1, sy = 1;
    if (state_ == State::Appearing) {
        float t = std::clamp((stateTime_ * 30 - kAppearDelay) / kAppearFrames, 0.0f, 1.0f);
        sx = t;
        sy = 1.25f + (1.0f - 1.25f) * t;
    }
    const XMMATRIX world = XMMatrixScaling(sx, sy, sx) * XMMatrixRotationY(heading_) *
                           XMMatrixTranslation(pos_.x, pos_.y, pos_.z);
    renderer_->SetMeshWorld(bodyMesh_, world);
    for (const auto& p : parts_)
        renderer_->SetMeshWorld(p.mesh, skinner_->Attach(p.joint, joints_[p.joint]) * world);
}

std::wstring Game::Status() const {
    std::wstring s = std::wstring(L"PLAY  ") + (team_ == Team::White ? L"White" : L"Black") + L" team   ";
    if (!matchStarted_)
        s += L"<font color=\"#ffd040\">Match starts in " + std::to_wstring(int(std::ceil(countdown_))) + L"</font>   ";
    for (const auto& m : monuments_) {
        if (m.castle) continue;
        s += L"Tower " + std::to_wstring(m.number) + L": " +
             (m.owner == Team::White ? L"White" : m.owner == Team::Black ? L"Black" : L"neutral") + L"   ";
    }
    if (building_) {
        for (const auto& m : monuments_) {
            if (m.castle || std::hypot(m.pos.x - pos_.x, m.pos.z - pos_.z) > kTowerInteractRadius) continue;
            s += std::wstring(m.owner == Team::None ? L"\nBuilding tower " : L"\nDestroying tower ") +
                 std::to_wstring(m.number) + L": " + std::to_wstring(int(100 * m.progress / kTowerBuildPoints)) + L"%";
        }
    }
    s += L"\n[WASD move, hold E build/destroy tower, drag orbit, wheel zoom, K debug: die]";
    return s;
}

std::wstring Game::CenterText() const {
    if (state_ != State::Dead) return {};
    std::wstring s = strings_.Get("TXMRE00101") + L"\n";  // "Choose the tower to respawn."
    auto opts = RespawnOptions();
    for (size_t i = 0; i < opts.size(); ++i) {
        std::wstring label = opts[i]->castle ? L"Castle" : L"Tower " + std::to_wstring(opts[i]->number);
        s += (i == respawnChoice_ ? L"<font color=\"#ffd040\">> " : L"   ") + std::to_wstring(i + 1) + L"  " + label +
             (i == respawnChoice_ ? L"</font>" : L"") + L"\n";
    }
    s += L"\n" + std::to_wstring(int(std::ceil(std::max(respawnTimer_, 0.0f)))) + L"   [1-9 / Tab select]";
    return s;
}

std::string Game::Describe() const {
    std::string s;
    char buf[200];
    for (const auto& m : monuments_) {
        std::snprintf(buf, sizeof(buf), "  %s %s #%d %s at (%.0f, %.0f, %.0f) rotY %.1f dir [%.0f, %.0f]\n",
                      m.castle ? "castle" : "tower ", m.tag.c_str(), m.number, TeamName(m.owner), m.pos.x, m.pos.y,
                      m.pos.z, m.rotY, m.dirMin, m.dirMax);
        s += buf;
    }
    s += "  respawn options:";
    for (const auto* m : RespawnOptions()) s += " " + (m->castle ? std::string("castle") : "tower" + std::to_string(m->number));
    return s + "\n";
}

}  // namespace hw
