// hwrt: Happy Wars replacement runtime, S1 model viewer.
//
//   hwrt ASSET.bres [--model NAME.rrm] [--textures OTHER.bres]... [--size WxH]
//        [--yaw DEG] [--pitch DEG] [--anim MOTION.bres [--clip NAME.rra] [--frame F]]
//        [--also PATH.bres#NAME.rrm]... [--sky PATH.bres#NAME.rrm]... [--zoom Z] [--pan RIGHT,FORWARD] [--screenshot OUT.bmp]
//   hwrt STAGE.bres --stage   terrain + node-placed props + sky dome (e.g. Data/stage/mini/sligB.bres)
//   hwrt STAGE.bres --play [--team white|black] [--own-tower N]... [--simulate SECONDS] [--navpath X,Z]
//        [--countdown SECONDS] [--test-respawn OPTION]   castle start, tower building, respawn menu (WASD, hold E, 1-9/Tab)
//   hwrt --ui loading [--lang en|jp|fr|gr|it|kr|sp|ch] [--tip TXTIPnnnnn]   (T next tip, L language)
//   hwrt --check DIR        parse every .rrm and .dds in BRES files below DIR (BFBR or plain)
//   hwrt --bfbr-hashes DIR  decode every BFBR file below DIR and print SHA-256 per file
//
// Input: left-drag or arrow keys orbit, WASD pan, wheel or +/- zoom, N/P next/previous model,
// C vertex colour, F wireframe, R reset camera, Space pause animation, [ ] previous/next clip,
// Esc quit. ASSET.bres may be an original BFBR file from Data/ or a decoded BRES.

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "anim.h"
#include "bfbr.h"
#include "bres.h"
#include "dds.h"
#include "collision.h"
#include "game.h"
#include "navmesh.h"
#include "renderer.h"
#include "rrm.h"
#include "strings.h"

namespace fs = std::filesystem;
using namespace hw;

namespace {

struct Args {
    fs::path bres;
    std::string model;
    std::vector<fs::path> textureBres;
    fs::path screenshot;
    fs::path checkDir;
    fs::path hashDir;
    fs::path animBres;
    std::string clip;
    float frame = -1;  // >= 0 fixes the animation frame (screenshots)
    std::string ui;    // rebuilt UI screen: "loading"
    std::vector<std::string> also;  // extra scene models: PATH.bres#NAME.rrm
    std::vector<std::string> sky;   // sky models, drawn around the camera
    bool stage = false;             // ASSET.bres is a stage: add its props and sky
    bool play = false;              // walk a character on the stage (implies stage)
    float simulate = 0;             // seconds of scripted forward input before a screenshot
    Team team = Team::White;        // play-mode side
    std::vector<int> ownTowers;     // debug: towers owned by the player's team at start
    int testRespawnChoice = -1;     // test: die, pick this respawn option, wait out the timer
    float countdown = 5;            // pre-match countdown (GameStartCountDown default)
    float finalYaw = 1e9f;          // test: camera yaw (degrees) after scripted movement
    int testBuild = 0;              // test: stand at tower N and hold the gimmick key
    bool testMenu = false;          // test: die and capture the respawn menu
    bool navpath = false;
    bool walkTo = false;            // test: follow the navmesh path to this point with the controller
    float walkX = 0, walkY = 0, walkZ = 0;
    float navX = 0, navZ = 0;       // --navpath goal
    float zoom = 1, panRight = 0, panForward = 0;
    std::string lang = "en";
    std::string tip;
    fs::path dataDir = "Data";
    uint32_t width = 1280, height = 720;
    float yaw = 35, pitch = 20;
};

struct App {
    Args args;
    Bres bres;
    std::vector<Bres> textureBres;
    std::vector<const BresEntry*> models;
    size_t current = 0;
    std::vector<Clip> clips;
    size_t clip = 0;
    std::unique_ptr<Skinner> skinner;
    float frame = 0;
    bool paused = false;
    std::vector<float> skinnedPos, skinnedNrm;
    std::unique_ptr<Game> game;  // --play
    PlayInput pendingInput;      // keys pressed since the last frame
    StringTable strings;
    std::string lang;
    std::vector<std::string> tips;
    size_t tip = 0;
    Renderer renderer;
    Camera camera;
    RenderOptions options;
    bool dragging = false;
    POINT last = {};
    HWND hwnd = nullptr;
};

App* g_app = nullptr;

std::string Stem(const std::string& name) {
    auto slash = name.find_last_of("/\\:");
    std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
    auto dot = base.find_last_of('.');
    return dot == std::string::npos ? base : base.substr(0, dot);
}

const BresEntry* FindTexture(const App& app, const std::string& texture) {
    if (texture.empty()) return nullptr;
    std::string want = Stem(texture) + ".dds";
    if (auto* e = app.bres.Find(want)) return e;
    for (const auto& b : app.textureBres)
        if (auto* e = b.Find(want)) return e;
    return nullptr;
}

// Resolves material textures; images keeps the decoded data alive until upload.
std::vector<const DdsImage*> LoadTextures(const App& app, const Model& model, const Bres* local,
                                          std::vector<std::unique_ptr<DdsImage>>& images) {
    std::vector<const DdsImage*> textures;
    for (const auto& mat : model.materials) {
        const BresEntry* tex = nullptr;
        if (local && !mat.texture.empty()) tex = local->Find(Stem(mat.texture) + ".dds");
        if (!tex) tex = FindTexture(app, mat.texture);
        if (!tex) {
            if (!mat.texture.empty())
                std::fprintf(stderr, "  texture not found: %s (material %s)\n", mat.texture.c_str(), mat.name.c_str());
            textures.push_back(nullptr);
            continue;
        }
        try {
            images.push_back(std::make_unique<DdsImage>(ParseDds(tex->data)));
            textures.push_back(images.back().get());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "  %s: %s\n", tex->name.c_str(), e.what());
            textures.push_back(nullptr);
        }
    }
    return textures;
}

void LoadExtras(App& app) {
    std::vector<std::pair<std::string, bool>> specs;
    for (const auto& s : app.args.also) specs.push_back({s, false});
    for (const auto& s : app.args.sky) specs.push_back({s, true});
    for (const auto& [spec, sky] : specs) {
        auto hash = spec.find('#');
        if (hash == std::string::npos) throw std::runtime_error("--also expects PATH.bres#NAME.rrm");
        Bres b = LoadBres(spec.substr(0, hash));
        const BresEntry* e = b.Find(spec.substr(hash + 1));
        if (!e) throw std::runtime_error("model not found: " + spec);
        Model m = ParseRrm(e->data);
        std::vector<std::unique_ptr<DdsImage>> images;
        app.renderer.AddModel(m, LoadTextures(app, m, &b, images), sky);
        std::printf("added %s: %u vertices, %zu triangles\n", e->name.c_str(), m.vertexCount, m.indices.size() / 3);
    }
}

void LoadCurrent(App& app) {
    const BresEntry* entry = app.models[app.current];
    Model model = ParseRrm(entry->data);
    std::vector<std::unique_ptr<DdsImage>> images;
    std::vector<const DdsImage*> textures = LoadTextures(app, model, nullptr, images);
    app.renderer.SetModel(model, textures);
    app.skinner = std::make_unique<Skinner>(model, entry->data);
    if (!app.skinner->Valid()) app.skinner.reset();
    std::printf("%s: %u vertices, %zu triangles, %zu submeshes, %zu materials", entry->name.c_str(),
                model.vertexCount, model.indices.size() / 3, model.submeshes.size(), model.materials.size());
    if (app.skinner) std::printf(", %zu joints", app.skinner->JointCount());
    std::printf("\n");
    LoadExtras(app);  // SetModel cleared the scene's extra meshes
    if (app.hwnd) {
        std::wstring title = L"hwrt - " + std::wstring(entry->name.begin(), entry->name.end()) +
                             L"   [drag/arrows orbit, WASD pan, wheel zoom, N/P model, [ ] clip, Space pause, "
                             L"C colour, F wire, R reset]";
        SetWindowTextW(app.hwnd, title.c_str());
    }
}

const Clip* CurrentClip(const App& app) {
    return app.skinner && !app.clips.empty() ? &app.clips[app.clip] : nullptr;
}

void SelectClip(App& app, size_t index) {
    if (app.clips.empty()) return;
    app.clip = index % app.clips.size();
    app.frame = 0;
    if (app.skinner)
        std::printf("clip %s: %u frames, %zu/%zu tracks bound\n", app.clips[app.clip].name.c_str(),
                    app.clips[app.clip].frames, app.skinner->BoundTracks(app.clips[app.clip]),
                    app.clips[app.clip].tracks.size());
}

void Animate(App& app, float seconds) {
    if (!app.skinner) return;
    if (!app.paused) app.frame += seconds * 30.0f;  // playback rate assumed to be 30 fps
    app.skinner->Pose(CurrentClip(app), app.frame, app.skinnedPos, app.skinnedNrm);
    app.renderer.UpdateVertices(app.skinnedPos, app.skinnedNrm);
}

const char* const kLanguages[] = {"en", "jp", "fr", "gr", "it", "kr", "sp", "ch"};

void LoadLanguage(App& app, const std::string& lang) {
    app.strings.Load(app.args.dataDir, lang);
    app.lang = lang;
    app.tips = app.strings.KeysWithPrefix("TXTIP");
    if (app.tips.empty()) throw std::runtime_error("no tips in language " + lang);
    app.tip = std::min(app.tip, app.tips.size() - 1);
    std::printf("language %s: %zu strings, %zu tips\n", lang.c_str(), app.strings.Size(), app.tips.size());
}

void LoadUi(App& app) {
    Bres common = LoadBres(app.args.dataDir / "scaleform" / "UI_common.bres");
    const BresEntry* photo = common.Find("now_pict1.dds");
    if (!photo) throw std::runtime_error("UI_common.bres has no now_pict1.dds");
    app.renderer.ui().SetImage("photo", ParseDds(photo->data), true);
    LoadLanguage(app, app.args.lang);
    if (!app.args.tip.empty()) {
        auto it = std::find(app.tips.begin(), app.tips.end(), app.args.tip);
        if (it == app.tips.end()) throw std::runtime_error("tip not found: " + app.args.tip);
        app.tip = size_t(it - app.tips.begin());
    }
}

PlayInput PollInput(App& app) {
    PlayInput in = app.pendingInput;  // edge-triggered keys collected in WndProc
    app.pendingInput = {};
    if (GetForegroundWindow() != app.hwnd) return in;
    auto down = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
    in.moveZ = float(down('W')) - float(down('S'));
    in.moveX = float(down('D')) - float(down('A'));
    in.gimmick = down('E');  // KeyboardCustomize "gimmick" = 69; there is no jump in the original
    return in;
}

void DrawUi(App& app, float seconds) {
    if (app.game) {
        app.renderer.ui().DrawPlay(app.game->Status(), app.game->CenterText());
    } else if (app.args.ui == "loading") {
        app.renderer.ui().DrawLoading(app.strings, app.lang, app.tips[app.tip], seconds);
    } else if (!app.models.empty()) {
        std::string s = app.models[app.current]->name;
        if (const Clip* c = CurrentClip(app))
            s += "   " + c->name + "  frame " + std::to_string(int(app.frame) % std::max(1u, c->frames));
        app.renderer.ui().DrawStatus(std::wstring(s.begin(), s.end()));
    }
}

void ResetCamera(App& app) {
    app.camera = Camera{};
    app.camera.yaw = app.args.yaw * 3.14159265f / 180.0f;
    app.camera.pitch = app.args.pitch * 3.14159265f / 180.0f;
    app.camera.zoom = app.args.zoom;
    app.camera.panRight = app.args.panRight;
    app.camera.panForward = app.args.panForward;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = g_app;
    switch (msg) {
        case WM_SIZE:
            if (app) app->renderer.Resize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_LBUTTONDOWN:
            app->dragging = true;
            app->last = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP:
            app->dragging = false;
            ReleaseCapture();
            return 0;
        case WM_MOUSEMOVE:
            if (app && app->dragging) {
                POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                app->camera.yaw -= (p.x - app->last.x) * 0.01f;
                app->camera.pitch = std::clamp(app->camera.pitch + (p.y - app->last.y) * 0.01f, -1.5f, 1.5f);
                app->last = p;
            }
            return 0;
        case WM_MOUSEWHEEL:
            app->camera.zoom = std::clamp(app->camera.zoom * (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.9f : 1.1f), 0.05f, 20.0f);
            return 0;
        case WM_KEYDOWN:
            if (app->game) {  // play mode: movement keys are polled; menu keys are queued
                if (wp >= '1' && wp <= '9') app->pendingInput.selectRespawn = int(wp - '1');
                if (wp == VK_TAB) app->pendingInput.cycleRespawn = true;
                if (wp == 'K') app->pendingInput.debugDie = true;
                if (wp == 'W' || wp == 'A' || wp == 'S' || wp == 'D' || wp == 'E' || wp == 'K' || wp == VK_TAB ||
                    wp == VK_SPACE || (wp >= '1' && wp <= '9'))
                    return 0;
            }
            switch (wp) {
                case VK_ESCAPE: DestroyWindow(hwnd); break;
                case VK_LEFT: app->camera.yaw += 0.1f; break;
                case VK_RIGHT: app->camera.yaw -= 0.1f; break;
                case VK_UP: app->camera.pitch = std::min(app->camera.pitch + 0.1f, 1.5f); break;
                case VK_DOWN: app->camera.pitch = std::max(app->camera.pitch - 0.1f, -1.5f); break;
                case VK_OEM_PLUS: case VK_ADD: app->camera.zoom *= 0.9f; break;
                case VK_OEM_MINUS: case VK_SUBTRACT: app->camera.zoom *= 1.1f; break;
                case 'C': app->options.vertexColor = !app->options.vertexColor; break;
                case 'F': app->options.wireframe = !app->options.wireframe; break;
                case 'W': app->camera.panForward += 0.04f * app->camera.zoom; break;
                case 'S': app->camera.panForward -= 0.04f * app->camera.zoom; break;
                case 'A': app->camera.panRight -= 0.04f * app->camera.zoom; break;
                case 'D': app->camera.panRight += 0.04f * app->camera.zoom; break;
                case 'R': ResetCamera(*app); break;
                case VK_SPACE: app->paused = !app->paused; break;
                case 'T': if (!app->tips.empty()) app->tip = (app->tip + 1) % app->tips.size(); break;
                case 'L':
                    if (!app->args.ui.empty()) {
                        size_t i = 0;
                        while (i < std::size(kLanguages) && app->lang != kLanguages[i]) ++i;
                        try { LoadLanguage(*app, kLanguages[(i + 1) % std::size(kLanguages)]); }
                        catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); }
                    }
                    break;
                case VK_OEM_4: SelectClip(*app, app->clip + app->clips.size() - 1); break;
                case VK_OEM_6: SelectClip(*app, app->clip + 1); break;
                case 'N': case 'P':
                    app->current = (app->current + (wp == 'N' ? 1 : app->models.size() - 1)) % app->models.size();
                    try { LoadCurrent(*app); } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); }
                    break;
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

Args ParseArgs(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + s);
            return argv[++i];
        };
        if (s == "--model") a.model = next();
        else if (s == "--textures") a.textureBres.push_back(next());
        else if (s == "--screenshot") a.screenshot = next();
        else if (s == "--check") a.checkDir = next();
        else if (s == "--bfbr-hashes") a.hashDir = next();
        else if (s == "--yaw") a.yaw = std::stof(next());
        else if (s == "--anim") a.animBres = next();
        else if (s == "--ui") a.ui = next();
        else if (s == "--also") a.also.push_back(next());
        else if (s == "--sky") a.sky.push_back(next());
        else if (s == "--stage") a.stage = true;
        else if (s == "--play") a.play = a.stage = true;
        else if (s == "--simulate") a.simulate = std::stof(next());
        else if (s == "--walk-to") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f,%f", &a.walkX, &a.walkY, &a.walkZ) != 3)
                throw std::runtime_error("bad --walk-to");
            a.walkTo = true;
        } else if (s == "--navpath") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f", &a.navX, &a.navZ) != 2) throw std::runtime_error("bad --navpath");
            a.navpath = true;
        } else if (s == "--team") {
            std::string v = next();
            if (v != "white" && v != "black") throw std::runtime_error("--team expects white or black");
            a.team = v == "white" ? Team::White : Team::Black;
        } else if (s == "--own-tower") {
            a.ownTowers.push_back(std::stoi(next()));
        } else if (s == "--final-yaw") {
            a.finalYaw = std::stof(next());
        } else if (s == "--countdown") {
            a.countdown = std::stof(next());
        } else if (s == "--test-build") {
            a.testBuild = std::stoi(next());
        } else if (s == "--test-menu") {
            a.testMenu = true;
        } else if (s == "--test-respawn") {
            a.testRespawnChoice = std::stoi(next());
        }
        else if (s == "--zoom") a.zoom = std::stof(next());
        else if (s == "--pan") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f", &a.panRight, &a.panForward) != 2) throw std::runtime_error("bad --pan");
        }
        else if (s == "--lang") a.lang = next();
        else if (s == "--tip") a.tip = next();
        else if (s == "--data") a.dataDir = next();
        else if (s == "--clip") a.clip = next();
        else if (s == "--frame") a.frame = std::stof(next());
        else if (s == "--pitch") a.pitch = std::stof(next());
        else if (s == "--size") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%ux%u", &a.width, &a.height) != 2) throw std::runtime_error("bad --size");
        } else if (!s.empty() && s[0] != '-' && a.bres.empty()) a.bres = s;
        else throw std::runtime_error("unknown argument " + s);
    }
    if (a.bres.empty() && a.checkDir.empty() && a.hashDir.empty() && a.ui.empty())
        throw std::runtime_error("usage: hwrt ASSET.bres [options] | hwrt --ui loading | hwrt --check DIR");
    return a;
}

int Check(const fs::path& dir) {
    size_t files = 0, models = 0, triangles = 0, textures = 0, failures = 0, ccps = 0, collTris = 0, navs = 0,
           navTris = 0;
    for (const auto& p : fs::recursive_directory_iterator(dir)) {
        if (p.path().extension() != ".bres") continue;
        ++files;
        try {
            Bres b = LoadBres(p.path());
            for (const auto& e : b.entries) {
                std::string ext = Lower(fs::path(e.name).extension().string());
                try {
                    if (ext == ".rrm") { triangles += ParseRrm(e.data).indices.size() / 3; ++models; }
                    else if (ext == ".dds") { ParseDds(e.data); ++textures; }
                    else if (ext == ".ccp") {
                        CollisionWorld cw;
                        cw.AddCcp(e.data);
                        collTris += cw.TriangleCount();
                        ++ccps;
                    } else if (ext == ".spd" && e.data.size() >= 4 && std::memcmp(e.data.data(), "navm", 4) == 0) {
                        NavMesh nm;
                        nm.Load(e.data);
                        navTris += nm.TriangleCount();
                        ++navs;
                    }
                } catch (const std::exception& ex) {
                    ++failures;
                    std::fprintf(stderr, "%s#%s: %s\n", p.path().string().c_str(), e.name.c_str(), ex.what());
                }
            }
        } catch (const std::exception& ex) {
            ++failures;
            std::fprintf(stderr, "%s: %s\n", p.path().string().c_str(), ex.what());
        }
    }
    std::printf("bres=%zu models=%zu triangles=%zu textures=%zu collision=%zu/%zu navmesh=%zu/%zu failures=%zu\n",
                files, models, triangles, textures, ccps, collTris, navs, navTris, failures);
    return failures ? 1 : 0;
}

// Prints "relative/path sha256 recovered" for every BFBR file below dir.
int BfbrHashes(const fs::path& dir) {
    size_t files = 0, recovered = 0, failures = 0;
    for (const auto& p : fs::recursive_directory_iterator(dir)) {
        if (!p.is_regular_file()) continue;
        Bytes raw = ReadFile(p.path());
        if (raw.size() < 4 || std::memcmp(raw.data(), "BFBR", 4) != 0) continue;
        std::string rel = fs::relative(p.path(), dir).generic_string();
        try {
            BfbrResult r = DecodeBfbr(raw);
            char hex[65];
            Sha256Hex(r.data, hex);
            std::printf("%s %s %d\n", rel.c_str(), hex, r.recoveredAdler ? 1 : 0);
            ++files;
            recovered += r.recoveredAdler;
        } catch (const std::exception& e) {
            ++failures;
            std::fprintf(stderr, "%s: %s\n", rel.c_str(), e.what());
        }
    }
    std::fprintf(stderr, "decoded=%zu recovered_adler=%zu failures=%zu\n", files, recovered, failures);
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep logs when a driver ends the process early
    try {
        App app;
        app.args = ParseArgs(argc, argv);
        if (!app.args.checkDir.empty()) return Check(app.args.checkDir);
        if (!app.args.hashDir.empty()) return BfbrHashes(app.args.hashDir);
        if (!app.args.ui.empty() && app.args.ui != "loading") throw std::runtime_error("unknown --ui screen");
        if (!app.args.bres.empty()) app.bres = LoadBres(app.args.bres);
        if (app.args.stage) {
            // Every model in the stage BRES: 00_sky.rrm is the sky, the largest is framed, the rest are added.
            // (Stages name terrain, props and animated parts inconsistently.)
            const std::string path = app.args.bres.string();
            const BresEntry* largest = nullptr;
            for (const auto& e : app.bres.entries)
                if (Lower(fs::path(e.name).extension().string()) == ".rrm" && Lower(e.name) != "00_sky.rrm" &&
                    (!largest || e.data.size() > largest->data.size()))
                    largest = &e;
            if (!largest) throw std::runtime_error("stage has no models");
            app.args.model = largest->name;
            for (const auto& e : app.bres.entries) {
                if (Lower(fs::path(e.name).extension().string()) != ".rrm" || &e == largest) continue;
                (Lower(e.name) == "00_sky.rrm" ? app.args.sky : app.args.also).push_back(path + "#" + e.name);
            }
        }
        for (const auto& p : app.args.textureBres) app.textureBres.push_back(LoadBres(p));
        for (const auto& e : app.bres.entries)
            if (Lower(fs::path(e.name).extension().string()) == ".rrm") app.models.push_back(&e);
        if (app.models.empty() && app.args.ui.empty())
            throw std::runtime_error("no .rrm model in " + app.args.bres.string());
        if (!app.args.model.empty()) {
            const BresEntry* want = app.bres.Find(app.args.model);
            if (!want) throw std::runtime_error("model not found: " + app.args.model);
            for (size_t i = 0; i < app.models.size(); ++i)
                if (app.models[i] == want) app.current = i;
        }
        if (!app.args.animBres.empty()) {
            Bres motion = LoadBres(app.args.animBres);
            for (const auto& e : motion.entries) {
                if (Lower(fs::path(e.name).extension().string()) != ".rra") continue;
                Clip c = ParseClip(e.data);
                c.name = e.name;  // the inner name is always "anm.rra"
                app.clips.push_back(std::move(c));
            }
            std::printf("loaded %zu clips from %s\n", app.clips.size(), app.args.animBres.string().c_str());
        }
        g_app = &app;
        ResetCamera(app);

        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"hwrt";
        RegisterClassW(&wc);
        RECT rc = {0, 0, LONG(app.args.width), LONG(app.args.height)};
        AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
        app.hwnd = CreateWindowW(L"hwrt", L"hwrt", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                 rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
        if (!app.hwnd) throw std::runtime_error("CreateWindow failed");
        app.renderer.Init(app.hwnd, app.args.width, app.args.height);
        if (!app.args.ui.empty()) LoadUi(app);
        if (!app.models.empty()) LoadCurrent(app);
        size_t clipIndex = 0;
        for (size_t i = 0; i < app.clips.size(); ++i)
            if (Lower(app.clips[i].name) == Lower(app.args.clip)) clipIndex = i;
        if (!app.args.clip.empty() && (app.clips.empty() || Lower(app.clips[clipIndex].name) != Lower(app.args.clip)))
            throw std::runtime_error("clip not found: " + app.args.clip);
        SelectClip(app, clipIndex);
        if (app.args.frame >= 0) {
            app.frame = app.args.frame;
            app.paused = true;
        }
        if (app.args.play) {
            app.game = std::make_unique<Game>();
            PlayOptions po;
            po.team = app.args.team;
            po.ownTowers = app.args.ownTowers;
            po.startCountdown = app.args.countdown;
            app.game->Init(app.renderer, app.bres, app.args.bres.stem().string(), app.args.dataDir, po);
            app.camera.zoom = app.args.zoom;
            app.game->Update(0, {}, app.camera);
            for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // finish appear_respawn
            for (float t = 0; t < app.args.simulate; t += 1.0f / 30) {  // scripted run for tests
                PlayInput in;
                in.moveZ = 1;
                app.game->Update(1.0f / 30, in, app.camera);
            }
            if (app.args.walkTo) {  // steer along navmesh waypoints using the normal controller
                auto path = app.game->Nav().Path(app.game->Position(), {app.args.walkX, app.args.walkY, app.args.walkZ});
                std::printf("walk-to: %zu waypoints, heights", path.size());
                for (size_t i = 0; i < path.size(); i += std::max<size_t>(1, path.size() / 12))
                    std::printf(" %.0f", path[i].y);
                std::printf("\n");
                size_t next = 0;
                float t = 0;
                while (next < path.size() && t < 90) {
                    const auto& p = app.game->Position();
                    float dx = path[next].x - p.x, dz = path[next].z - p.z;
                    if (std::sqrt(dx * dx + dz * dz) < 60) {
                        ++next;
                        continue;
                    }
                    app.camera.yaw = std::atan2(-dx, dz);  // forward points at the waypoint
                    PlayInput in;
                    in.moveZ = 1;
                    app.game->Update(1.0f / 30, in, app.camera);
                    t += 1.0f / 30;
                }
                const auto& p = app.game->Position();
                std::printf("walk-to: reached %zu/%zu waypoints in %.1fs, at (%.0f, %.0f, %.0f)\n", next, path.size(), t,
                            p.x, p.y, p.z);
            }
            if (app.args.navpath) {
                auto path = app.game->Nav().Path(app.game->Position(), {app.args.navX, 0, app.args.navZ});
                float len = 0;
                for (size_t i = 1; i < path.size(); ++i) {
                    float dx = path[i].x - path[i - 1].x, dy = path[i].y - path[i - 1].y, dz = path[i].z - path[i - 1].z;
                    len += std::sqrt(dx * dx + dy * dy + dz * dz);
                }
                std::printf("navpath: %zu nodes, length %.0f\n", path.size(), len);
            }
            if (app.args.simulate > 0) {
                const auto& p = app.game->Position();
                std::printf("after %.1fs: (%.0f, %.0f, %.0f) %s\n", app.args.simulate, p.x, p.y, p.z,
                            app.game->OnGround() ? "ground" : "air");
            }
            if (app.args.testBuild > 0) {
                if (!app.game->DebugPlaceAtTower(app.args.testBuild)) throw std::runtime_error("no such tower");
                for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);
                PlayInput hold;
                hold.gimmick = true;
                float held = 0;
                while (held < 40 && app.game->Describe().find("tower" + std::to_string(app.args.testBuild)) == std::string::npos) {
                    app.game->Update(1.0f / 30, hold, app.camera);
                    held += 1.0f / 30;
                }
                std::printf("held gimmick %.1fs\n%s", held, app.game->Describe().c_str());
            }
            if (app.args.testMenu) {
                PlayInput die;
                die.debugDie = true;
                app.game->Update(1.0f / 30, die, app.camera);
                for (int i = 0; i < 60; ++i) app.game->Update(1.0f / 30, {}, app.camera);
            }
            if (app.args.testRespawnChoice >= 0) {  // die, choose, and wait out the respawn timer
                PlayInput die;
                die.debugDie = true;
                app.game->Update(1.0f / 30, die, app.camera);
                PlayInput pick;
                pick.selectRespawn = app.args.testRespawnChoice;
                app.game->Update(1.0f / 30, pick, app.camera);
                float waited = 2.0f / 30;
                while (!app.game->Alive() && waited < 60) {
                    app.game->Update(1.0f / 30, {}, app.camera);
                    waited += 1.0f / 30;
                }
                const auto& p = app.game->Position();
                std::printf("respawned after %.1fs at (%.0f, %.0f, %.0f)\n", waited, p.x, p.y, p.z);
                for (int i = 0; i < 20; ++i) app.game->Update(1.0f / 30, {}, app.camera);  // finish appearing
            }
        }

        if (app.game && app.args.finalYaw < 1e8f) {
            app.camera.yaw = app.args.finalYaw * 3.14159265f / 180.0f;
            app.game->Update(0, {}, app.camera);
        }
        if (!app.args.screenshot.empty()) {  // headless capture for tests
            Animate(app, 0);
            app.renderer.Render(app.camera, app.options);
            DrawUi(app, 0.75f);
            app.renderer.SaveBmp(app.args.screenshot);
            std::printf("saved %s\n", app.args.screenshot.string().c_str());
            DestroyWindow(app.hwnd);
            return 0;
        }
        ShowWindow(app.hwnd, SW_SHOW);
        MSG msg = {};
        const ULONGLONG start = GetTickCount64();
        ULONGLONG lastTick = start;
        while (msg.message != WM_QUIT) {
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }
            ULONGLONG now = GetTickCount64();
            if (app.game) app.game->Update(float(now - lastTick) / 1000.0f, PollInput(app), app.camera);
            else Animate(app, float(now - lastTick) / 1000.0f);
            lastTick = now;
            app.renderer.Render(app.camera, app.options);
            DrawUi(app, float(now - start) / 1000.0f);
            app.renderer.Present();
        }
        g_app = nullptr;
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
