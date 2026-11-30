#include "sgfx_player.h"

#include <algorithm>
#include <vector>

namespace hw {

SgfxInstance* SgfxInstance::Child(const std::string& childName) const {
    for (const auto& [d, c] : children)
        if (c->name == childName) return c.get();
    return nullptr;
}

std::string SgfxInstance::Path() const {
    if (!parent) return "";
    const std::string up = parent->Path();
    return up.empty() ? name : up + "." + name;
}

void (*g_sgfxUnbind)(void* script) = nullptr;

SgfxPlayer::SgfxPlayer(const SgfxMovie& movie) : movie_(&movie) {
    root_ = std::make_unique<SgfxInstance>();
    root_->kind = SgfxInstance::Kind::Sprite;
    root_->sprite = &movie.root;
    root_->name = "_root";
}

void SgfxPlayer::Start() {
    if (onCreate) onCreate(*root_);
    ApplyFrame(*root_, 0);
    QueueActions(*root_);
    RunQueued();
}

SgfxInstance* SgfxPlayer::Attach(SgfxInstance& parent, uint16_t character, const std::string& name, int depth) {
    auto inst = character ? Create(character, &parent) : std::make_unique<SgfxInstance>();
    if (!character) {
        inst->kind = SgfxInstance::Kind::Sprite;
        inst->parent = &parent;
        inst->born = tick_;
    }
    inst->name = name;
    inst->depth = depth;
    inst->fromTimeline = false;
    SgfxInstance* raw = inst.get();
    parent.children[depth] = std::move(inst);
    if (raw->sprite) ApplyFrame(*raw, 0);
    if (onCreate) onCreate(*raw);
    if (raw->sprite) QueueActions(*raw);
    RunQueued();
    return raw;
}

SgfxInstance* SgfxPlayer::AttachText(SgfxInstance& parent, const std::string& name, int depth, const SgfxText& def) {
    auto inst = std::make_unique<SgfxInstance>();
    inst->kind = SgfxInstance::Kind::Text;
    inst->parent = &parent;
    inst->name = name;
    inst->depth = depth;
    inst->fromTimeline = false;
    inst->born = tick_;
    SgfxInstance* raw = inst.get();
    scriptTexts[raw] = def;
    parent.children[depth] = std::move(inst);
    if (onCreate) onCreate(*raw);
    return raw;
}

void SgfxPlayer::Remove(SgfxInstance& inst) {
    if (!inst.parent) return;
    scriptTexts.erase(&inst);
    inst.parent->children.erase(inst.depth);
}

void SgfxPlayer::SwapDepths(SgfxInstance& inst, int depth) {
    if (!inst.parent || inst.depth == depth) return;
    auto& kids = inst.parent->children;
    auto self = std::move(kids[inst.depth]);
    kids.erase(inst.depth);
    auto other = kids.find(depth);
    if (other != kids.end()) {
        auto o = std::move(other->second);
        kids.erase(other);
        o->depth = inst.depth;
        kids[o->depth] = std::move(o);
    }
    self->depth = depth;
    kids[depth] = std::move(self);
}

SgfxInstance* SgfxPlayer::Find(const std::string& path) {
    SgfxInstance* at = root_.get();
    size_t pos = 0;
    while (at && pos < path.size()) {
        const size_t dot = path.find('.', pos);
        const std::string part = path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        at = at->Child(part);
        pos = dot == std::string::npos ? path.size() : dot + 1;
    }
    return at;
}

std::unique_ptr<SgfxInstance> SgfxPlayer::Create(uint16_t character, SgfxInstance* parent) {
    if (auto a = movie_->aliases.find(character); a != movie_->aliases.end()) character = a->second;  // import slot
    auto inst = std::make_unique<SgfxInstance>();
    inst->character = character;
    inst->parent = parent;
    inst->born = tick_;
    int depth = 0;
    bool cyclic = false;  // a sprite placed inside itself (bad data or id clash) would recurse forever
    for (const SgfxInstance* p = parent; p; p = p->parent, ++depth)
        if (p->character == character && p->parent) cyclic = true;
    if (auto sp = movie_->sprites.find(character); sp != movie_->sprites.end() && !cyclic && depth < 64) {
        inst->kind = SgfxInstance::Kind::Sprite;
        inst->sprite = &sp->second;
    } else if (movie_->shapes.count(character)) {
        inst->kind = SgfxInstance::Kind::Shape;
    } else if (movie_->texts.count(character)) {
        inst->kind = SgfxInstance::Kind::Text;
    }
    return inst;
}

void SgfxPlayer::ApplyFrame(SgfxInstance& clip, int frame) {
    if (!clip.sprite || frame < 0 || frame >= int(clip.sprite->frames.size())) return;
    for (const SgfxPlace& p : clip.sprite->frames[frame].ops) {
        if (p.remove) {
            clip.children.erase(p.depth);
            continue;
        }
        auto it = clip.children.find(p.depth);
        const bool replace = it != clip.children.end() && p.hasChar && it->second->character != p.character;
        if (!p.move || it == clip.children.end() || replace) {
            if (!p.hasChar) continue;
            if (reuse_ && !replace) {  // rewinding: the same character at the same depth keeps its instance
                auto r = reuse_->find(p.depth);
                if (r != reuse_->end() && r->second->character == p.character) {
                    auto inst = std::move(r->second);
                    reuse_->erase(r);
                    inst->matrix = p.hasMatrix ? p.matrix : SgfxMatrix{};
                    inst->cxform = p.hasCxform ? p.cxform : SgfxCxform{};
                    if (p.hasName) inst->name = p.name;
                    inst->clipDepth = p.hasClip ? p.clipDepth : 0;
                    clip.children[p.depth] = std::move(inst);
                    continue;
                }
            }
            auto inst = Create(p.character, &clip);
            inst->depth = p.depth;
            if (replace) {  // a move that swaps the character keeps the old transform unless given
                inst->matrix = it->second->matrix, inst->cxform = it->second->cxform, inst->name = it->second->name;
            }
            if (p.hasMatrix) inst->matrix = p.matrix;
            if (p.hasCxform) inst->cxform = p.cxform;
            if (p.hasName) inst->name = p.name;
            if (p.hasClip) inst->clipDepth = p.clipDepth;
            inst->visible = p.visible;
            inst->blend = p.blend;
            inst->filters = p.filters;
            SgfxInstance* raw = inst.get();
            clip.children[p.depth] = std::move(inst);
            if (raw->sprite) ApplyFrame(*raw, 0);
            // onClipEvent(construct / initialize) on the placement: AS2 component parameters (this.param = value),
            // set before the class constructor runs (onCreate binds the class).
            if (onPrepare && !p.clipActions.empty()) onPrepare(*raw);
            if (onFrameActions)
                for (const auto& [flags, code] : p.clipActions)
                    if (flags & (0x40000u | 0x200u)) onFrameActions(*raw, code);
            if (onCreate) onCreate(*raw);
            if (raw->sprite) QueueActions(*raw);
            continue;
        }
        SgfxInstance& e = *it->second;
        if (p.hasMatrix) e.matrix = p.matrix;
        if (p.hasCxform) e.cxform = p.cxform;
        if (p.hasName) e.name = p.name;
        if (p.hasClip) e.clipDepth = p.clipDepth;
        if (p.blend) e.blend = p.blend;
        if (!p.filters.empty()) e.filters = p.filters;
    }
}

void SgfxPlayer::Seek(SgfxInstance& clip, int frame) {
    if (!clip.sprite) return;
    frame = std::clamp(frame, 0, clip.TotalFrames() - 1);
    if (frame < clip.frame) {
        // Rewind (Flash rule): replay from the first frame, but an instance placed again at the same depth with the
        // same character survives, keeping its identity and script object (e.g. setupStageSelect stores the key-help
        // buttons, then openStageSelect plays the panel from "start"). Only the others are destroyed.
        std::map<int, std::unique_ptr<SgfxInstance>> keep;
        for (auto it = clip.children.begin(); it != clip.children.end();) {
            if (it->second->fromTimeline) {
                keep[it->first] = std::move(it->second);
                it = clip.children.erase(it);
            } else {
                ++it;
            }
        }
        auto* saved = reuse_;
        reuse_ = &keep;
        clip.frame = 0;
        ApplyFrame(clip, 0);
        for (int f = 1; f <= frame; ++f) ApplyFrame(clip, f);
        reuse_ = saved;
        clip.frame = frame;
        return;  // `keep` leftovers are destroyed here
    }
    for (int f = clip.frame + 1; f <= frame; ++f) ApplyFrame(clip, f);
    clip.frame = frame;
}

void SgfxPlayer::GotoFrame(SgfxInstance& clip, int frame, bool play) {
    if (!clip.sprite) return;
    Seek(clip, frame);
    clip.playing = play;
    QueueActions(clip);
    if (scriptDepth_ == 0) RunQueued();  // inside a script: run when the outermost one ends (EndScript)
}

bool SgfxPlayer::GotoLabel(SgfxInstance& clip, const std::string& label, bool play) {
    if (!clip.sprite) return false;
    auto it = clip.sprite->labels.find(label);
    if (it == clip.sprite->labels.end()) return false;
    GotoFrame(clip, it->second, play);
    return true;
}

void SgfxPlayer::QueueActions(SgfxInstance& clip) {
    if (!clip.sprite || clip.frame >= int(clip.sprite->frames.size())) return;
    for (const Bytes& a : clip.sprite->frames[clip.frame].actions) queued_.push_back({&clip, clip.serial, &a});
}

// Whether `clip` is still in the tree, found by walking down from the root: the pointer is compared, never
// dereferenced, until it is found. An earlier action, or a nested RunQueued from a script's goto, may have freed it;
// the old upward walk through clip->parent read freed memory (random access violations on the result screen,
// 2026-11-02). The serial rejects a new instance that reuses a freed one's address.
bool SgfxPlayer::Live(const SgfxInstance* clip, uint64_t serial) const {
    std::function<bool(const SgfxInstance&)> has = [&](const SgfxInstance& n) {
        if (&n == clip) return true;
        for (const auto& [d, c] : n.children)
            if (has(*c)) return true;
        return false;
    };
    return root_ && has(*root_) && clip->serial == serial;
}

void SgfxPlayer::RunQueued() {
    // Actions may queue more (goto, new instances); run until empty. Instances removed meanwhile are skipped.
    while (!queued_.empty()) {
        auto batch = std::move(queued_);
        queued_.clear();
        for (const Queued& q : batch) {
            if (onFrameActions && Live(q.clip, q.serial)) onFrameActions(*q.clip, *q.actions);
        }
    }
}

void SgfxPlayer::AdvanceClip(SgfxInstance& c) {
    // Parent first; clips created during this tick start on their first frame and do not advance yet. A clip's
    // Seek only changes its own children, so iterating them afterwards is safe.
    if (c.sprite && c.playing && c.TotalFrames() > 1 && c.born != tick_) {
        const int next = c.frame + 1 >= c.TotalFrames() ? 0 : c.frame + 1;
        Seek(c, next);
        QueueActions(c);
    }
    for (auto& [d, ch] : c.children) AdvanceClip(*ch);
}

void SgfxPlayer::Advance() {
    ++tick_;
    AdvanceClip(*root_);
    RunQueued();
}

}  // namespace hw
