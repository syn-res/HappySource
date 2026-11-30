// Runtime of a GFx movie (sgfx.h): a tree of live instances, each sprite with its own current frame and
// play state, updated by its timeline's place/move/remove ops. ActionScript (as2.h) drives it through this API.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>

#include "sgfx.h"

namespace hw {

// Called when an instance is destroyed with its script object (set by the AS VM to unbind it).
extern void (*g_sgfxUnbind)(void* script);
inline uint64_t g_sgfxNextSerial = 1;

struct SgfxInstance {
    ~SgfxInstance() {
        if (script && g_sgfxUnbind) g_sgfxUnbind(script);
    }
    uint64_t serial = g_sgfxNextSerial++;  // process-unique: a freed instance's address can be reused by a new one
    enum class Kind { Sprite, Shape, Text, Other } kind = Kind::Other;
    uint16_t character = 0;
    const SgfxSprite* sprite = nullptr;  // timeline (Sprite kind; the root uses the movie's root timeline)
    std::string name;
    int depth = 0;
    SgfxMatrix matrix;
    SgfxCxform cxform;
    bool visible = true;
    int clipDepth = 0;
    int blend = 0;                       // SWF blend mode (8 = add)
    bool hasTextBounds = false;          // Text kind: box resized by script (_width / _height), local twips
    SgfxRect textBounds;
    std::vector<SgfxFilter> filters;     // drop shadow / glow / blur
    int frame = 0;                       // current frame, 0-based
    bool playing = true;
    bool fromTimeline = true;            // placed by the parent's timeline (removed when it rewinds)
    std::wstring text;                   // Text kind: current text (markup); initial text when !textSet
    bool textSet = false;
    int alignOverride = -1;              // Text kind: TextField.setTextFormat({align}) (0 left, 1 right, 2 centre); -1 = authored
    SgfxInstance* parent = nullptr;
    std::map<int, std::unique_ptr<SgfxInstance>> children;  // by depth
    void* script = nullptr;              // the ActionScript object bound to this instance (as2.h)
    int born = 0;                        // player tick that created it
    // loadMovie("img://...") content: an image key in the view's atlases, drawn at the clip origin at this size
    // (twips), in place of the clip's own content (Flash replaces a clip's content with the loaded one).
    std::string loadedImage;
    float loadedW = 0, loadedH = 0;
    float loadedClip[3] = {0, 0, 0};  // optional circle (root-space twips: centre x, y, radius) the image is clipped to

    SgfxInstance* Child(const std::string& childName) const;
    std::string Path() const;            // dot path from the root ("menu.listL")
    int TotalFrames() const { return sprite ? int(sprite->frames.size()) : 1; }
};

class SgfxPlayer {
public:
    explicit SgfxPlayer(const SgfxMovie& movie);
    void Start();  // builds the root's first frame and runs its actions (after hooks are set)
    const SgfxMovie& movie() const { return *movie_; }
    SgfxInstance& Root() { return *root_; }
    const SgfxInstance& Root() const { return *root_; }
    SgfxInstance* Find(const std::string& path);  // dot path; "" = root

    // Timeline control (MovieClip semantics). frame is 0-based. Frame actions run through the action hook.
    void GotoFrame(SgfxInstance& clip, int frame, bool play);
    bool GotoLabel(SgfxInstance& clip, const std::string& label, bool play);
    // One movie frame: every playing sprite advances (looping at its end), then frame actions run.
    void Advance();
    // Script-created instances (attachMovie, createEmptyMovieClip, createTextField); character 0 = empty clip.
    SgfxInstance* Attach(SgfxInstance& parent, uint16_t character, const std::string& name, int depth);
    SgfxInstance* AttachText(SgfxInstance& parent, const std::string& name, int depth, const SgfxText& def);
    void Remove(SgfxInstance& inst);
    void SwapDepths(SgfxInstance& inst, int depth);
    std::map<const SgfxInstance*, SgfxText> scriptTexts;  // definitions of createTextField fields

    // Called for each DoAction block of a frame that a clip enters (in display order). Set by the AS VM.
    std::function<void(SgfxInstance& clip, const Bytes& actions)> onFrameActions;
    // Called when an instance is created (the VM binds an object to it).
    std::function<void(SgfxInstance& inst)> onCreate;
    // Before a placed instance's construct / initialize clip actions run (the VM attaches the class prototype).
    std::function<void(SgfxInstance& inst)> onPrepare;
    // Script nesting (the VM brackets every executed action block). A goto inside a script only queues the target
    // frame's actions; they run when the outermost script ends, as in Flash: `gotoAndStop(x); play();` keeps the
    // frame's own stop() last (result.sgfx openScreen: gotoLabel a0 + play would otherwise land on a1).
    void BeginScript() { ++scriptDepth_; }
    void EndScript() {
        if (--scriptDepth_ == 0) RunQueued();
    }

private:
    int scriptDepth_ = 0;
    void ApplyFrame(SgfxInstance& clip, int frame);       // ops of exactly that frame
    void Seek(SgfxInstance& clip, int frame);             // frame state without running actions in between
    std::unique_ptr<SgfxInstance> Create(uint16_t character, SgfxInstance* parent);
    void QueueActions(SgfxInstance& clip);
    void RunQueued();
    void AdvanceClip(SgfxInstance& clip);
    int tick_ = 0;

    const SgfxMovie* movie_;
    std::unique_ptr<SgfxInstance> root_;
    struct Queued {
        SgfxInstance* clip;  // may be freed by the time it runs: checked by Live() without dereferencing
        uint64_t serial;
        const Bytes* actions;  // owned by the movie definition (stable)
    };
    std::vector<Queued> queued_;
    bool Live(const SgfxInstance* clip, uint64_t serial) const;
    std::map<int, std::unique_ptr<SgfxInstance>>* reuse_ = nullptr;  // instances kept across a rewind (Seek)
};

}  // namespace hw
