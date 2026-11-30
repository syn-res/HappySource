// S2 playable slice: a warrior on a stage with the base game's castle/tower spawn rules.
// Sources for every rule and value: docs/GAMEPLAY_RESEARCH.md.
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "anim.h"
#include "collision.h"
#include "navmesh.h"
#include "renderer.h"
#include "strings.h"

namespace hw {

enum class Team { None, White, Black };

struct PlayInput {
    float moveX = 0, moveZ = 0;  // camera-relative stick, each in [-1, 1]
    bool gimmick = false;        // held: build or destroy a tower (default key E, KeyboardCustomize "gimmick")
    int selectRespawn = -1;      // respawn menu: pick option index (keys 1-9)
    bool cycleRespawn = false;   // respawn menu: next option (Tab)
    bool debugDie = false;       // debug only (K): no such control in the original
};

struct PlayOptions {
    Team team = Team::White;     // the tutorial's player side
    std::vector<int> ownTowers;  // debug: towers (by number) owned by the player's team at start
    float startCountdown = 5;    // sq_test_game_config.nut GameStartCountDown default (seconds)
};

class Game {
public:
    // stage is the stage BRES (collision, navmesh, stage_setting.nut); stageName its stem (e.g. "sligB").
    void Init(Renderer& renderer, const Bres& stage, const std::string& stageName,
              const std::filesystem::path& dataDir, const PlayOptions& options);
    void Update(float dt, const PlayInput& input, Camera& camera);
    std::wstring Status() const;
    std::wstring CenterText() const;  // respawn menu; empty while alive
    const DirectX::XMFLOAT3& Position() const { return pos_; }
    bool OnGround() const { return onGround_; }
    bool Alive() const { return state_ != State::Dead; }
    bool MatchStarted() const { return matchStarted_; }
    const NavMesh& Nav() const { return nav_; }
    std::string Describe() const;  // monuments and respawn options, for logs and tests
    bool DebugPlaceAtTower(int number);  // tests: stand beside a tower regardless of owner

private:
    struct Monument {
        std::string tag;
        bool castle = false;
        int number = 0;        // tower number (FieldMonument param0_)
        Team owner = Team::None;
        DirectX::XMFLOAT3 pos = {};
        float rotY = 0;                // degrees
        float dirMin = 0, dirMax = 0;  // param1_/param2_: respawn direction range, degrees (inferred)
        size_t mesh[2] = {};           // team models: [0] Black (model "A"), [1] White (model "B") (inferred)
        float progress = 0;            // build or destroy progress, in ConstructSpeed units
    };
    struct Part {
        size_t mesh;
        int joint;
    };
    enum class State { Alive, Dead, Appearing };
    struct Gate {  // castle gate: skinned door lifted by its _000_open clip (gimmick_castle_gate "open")
        Team team = Team::None;
        size_t mesh = 0;
        std::unique_ptr<Skinner> skin;
        Clip clip;
        float frame = 0, lift = -1;
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT3 pos;
        Bytes chit;            // ggat01_chit.ccp, moved with the door
        CollisionWorld collision;
    };
    void UpdateGates(float dt);

    void LoadMonuments(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir);
    void LoadStartBarriers(const std::string& stageName, const std::filesystem::path& dataDir);
    void LoadStageGimmicks(const Bres& stage, const std::string& stageName, const std::filesystem::path& dataDir);
    void StartMatch();
    void RefreshMonumentVisibility();
    std::vector<const Monument*> RespawnOptions() const;
    bool SpawnPoint(const Monument& m, DirectX::XMFLOAT3& pos, float& yawDeg) const;
    void Spawn(const Monument& m);
    void Die();
    void PoseCharacter();
    Monument* NearestTower(float maxDist);

    Renderer* renderer_ = nullptr;
    CollisionWorld collision_;
    CollisionWorld barriers_;          // start KeepOut/KeepOutChit collision until the match starts
    std::vector<size_t> barrierMeshes_;
    std::vector<std::unique_ptr<Gate>> gates_;
    bool matchStarted_ = false;
    float countdown_ = 5;
    NavMesh nav_;
    StringTable strings_;
    Team team_ = Team::White;
    std::vector<Monument> monuments_;

    Model body_;
    std::unique_ptr<Skinner> skinner_;
    size_t bodyMesh_ = 0;
    std::vector<Part> parts_;
    std::vector<Clip> clips_;
    const Clip *run_ = nullptr, *wait_ = nullptr, *build_ = nullptr, *current_ = nullptr;
    float frame_ = 0;

    // Loaded from Data/json/player (PlayerBasicParam "normal", PlayerJobParam warriorParam_ Lvl1).
    float moveSpeed_ = 8.5f, constructSpeed_ = 100, turnSpeed_ = 880, fallDieY_ = -7000, fallDistance_ = 125;

    State state_ = State::Alive;
    float stateTime_ = 0, respawnTimer_ = 0;
    size_t respawnChoice_ = 0;
    std::string lastSpawnTag_;
    DirectX::XMFLOAT3 pos_ = {}, vel_ = {};
    float heading_ = 0;  // radians
    float appearScale_[3] = {1, 1, 1};
    bool onGround_ = false, building_ = false;
    std::vector<float> skinPos_, skinNrm_;
    std::vector<DirectX::XMFLOAT4X4> joints_;
};

}  // namespace hw
