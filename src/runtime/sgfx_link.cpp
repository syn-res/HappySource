#include "sgfx_link.h"

#include <cstdio>
#include <cstdlib>

#include <algorithm>
#include <map>
#include <memory>

namespace hw {

std::pair<std::string, std::string> ImportLocation(const std::string& url, const std::string& hostArchive) {
    std::string u = url;
    for (auto& c : u)
        if (c == '\\') c = '/';
    const size_t slash = u.rfind('/');
    std::string file = slash == std::string::npos ? u : u.substr(slash + 1);
    if (const size_t dot = file.rfind('.'); dot != std::string::npos) file = file.substr(0, dot);
    std::string dir;
    if (slash != std::string::npos) {
        const std::string head = u.substr(0, slash);
        const size_t s2 = head.rfind('/');
        dir = s2 == std::string::npos ? head : head.substr(s2 + 1);
    }
    if (dir.empty() || dir == "..") return {hostArchive, file + ".sgfx"};
    return {dir + ".bres", file + ".sgfx"};
}

namespace {

struct Linker {
    SgfxMovie& host;
    const SgfxLoader& load;
    SgfxLinkResult result;
    uint16_t nextId = 1;
    struct Source {
        std::unique_ptr<SgfxMovie> movie;
        std::string archive;
        std::map<uint16_t, uint16_t> copied;  // source id -> host id
        bool initDone = false;
    };
    std::map<std::string, Source> sources;  // by url
    int depth = 0;

    uint16_t Fresh() {
        while (host.shapes.count(nextId) || host.sprites.count(nextId) || host.texts.count(nextId) || host.images.count(nextId) ||
               host.subImages.count(nextId))
            ++nextId;
        return nextId++;
    }

    Source* Open(const std::string& url) {
        auto it = sources.find(url);
        if (it != sources.end()) return it->second.movie ? &it->second : nullptr;
        Source s;
        s.movie = std::make_unique<SgfxMovie>();
        if (!load(url, *s.movie, s.archive)) s.movie.reset();
        auto& slot = sources[url] = std::move(s);
        return slot.movie ? &slot : nullptr;
    }

    // Copies source character `id` (and its dependencies) into the host; `as` forces the host id (import slot).
    uint16_t Copy(Source& src, uint16_t id, uint16_t as = 0) {
        // Id 0 is "no character" except for GFx external images, which may use it (dialog.sgfx's dialog_IC.dds is
        // image 0). Returning 0 for it made the imported dialog's sub-images point at the host's own image 0
        // (option.sgfx's ophelp_y.dds, a controller picture) instead of the dialog's frame and button art.
        if (!id && !src.movie->images.count(0)) return 0;
        if (auto c = src.copied.find(id); c != src.copied.end()) {
            // Already copied under another id (e.g. dialog.swf imports keyhelp2#keyhelp too, before the host's own
            // import of it): the host's import slot `as` must still be defined, or the host placed an undefined
            // character there (option.sgfx's keyHelp showed nothing). The slot becomes an alias of the copy, so the
            // instance also gets the copy's class (Gemini.KeyHelp.Core is registered under the copy's id).
            if (as && as != c->second) {
                host.aliases[as] = c->second;
                return as;
            }
            return c->second;
        }
        const SgfxMovie& m = *src.movie;
        // A character the source itself imports: resolve through its own import table.
        for (const auto& imp : m.imports)
            if (auto s = imp.symbols.find(id); s != imp.symbols.end()) {
                if (depth > 4) return 0;
                Source* inner = Open(imp.url);
                if (!inner) return 0;
                auto e = inner->movie->exports.find(s->second);
                if (e == inner->movie->exports.end()) return 0;
                ++depth;
                const uint16_t r = Copy(*inner, e->second, as);
                --depth;
                src.copied[id] = r;
                return r;
            }
        const uint16_t nid = as ? as : Fresh();
        src.copied[id] = nid;  // before recursing (sprites may reference themselves through children)
        if (auto sh = m.shapes.find(id); sh != m.shapes.end()) {
            SgfxShape s = sh->second;
            for (auto& f : s.fills)
                // 65535 is SWF's "no bitmap" (a placeholder fill). Copying it allocated a fresh host id that
                // stayed undefined until a later import's image took it: the imported dialog's frame and buttons
                // then drew that image (an Xbox controller picture from the options movie).
                if (f.kind == SgfxFill::Kind::Bitmap && f.bitmap != 0xFFFF) f.bitmap = Copy(src, f.bitmap);
            host.shapes[nid] = std::move(s);
        } else if (auto sp = m.sprites.find(id); sp != m.sprites.end()) {
            SgfxSprite s = sp->second;
            for (auto& fr : s.frames)
                for (auto& op : fr.ops)
                    if (op.hasChar) op.character = Copy(src, op.character);
            host.sprites[nid] = std::move(s);
        } else if (auto tx = m.texts.find(id); tx != m.texts.end()) {
            SgfxText t = tx->second;
            t.font = Copy(src, t.font);
            host.texts[nid] = std::move(t);
        } else if (auto fo = m.fonts.find(id); fo != m.fonts.end()) {
            host.fonts[nid] = fo->second;
        } else if (auto im = m.images.find(id); im != m.images.end()) {
            // The host keys imported DDS files as "archive:file": archives reuse file names, and a bare name made
            // the imported dialog draw the options movie's same-named DDS (an Xbox controller picture).
            host.images[nid] = im->second;
            host.images[nid].file = src.archive + ":" + im->second.file;
            result.images.push_back({src.archive, im->second.file});
        } else if (auto si = m.subImages.find(id); si != m.subImages.end()) {
            SgfxSubImage s = si->second;
            const uint16_t srcImage = s.image;
            s.image = Copy(src, s.image);
            if (std::getenv("HW_DBG_LINK"))
                std::printf("DBG link %s sub %u -> %u: image %u -> %u (%s)\n", src.archive.c_str(), id, nid, srcImage, s.image,
                            m.images.count(srcImage) ? m.images.at(srcImage).file.c_str() : "not an image in source");
            host.subImages[nid] = s;
        } else {
            return nid;  // fonts and other definitions the runtime does not draw
        }
        if (auto g = m.scalingGrids.find(id); g != m.scalingGrids.end()) host.scalingGrids[nid] = g->second;
        for (const auto& [name, eid] : m.exports)  // keep linkage names for Object.registerClass
            if (eid == id && !host.exports.count(name)) host.exports[name] = nid;
        return nid;
    }
};

}  // namespace

SgfxLinkResult LinkImports(SgfxMovie& host, const SgfxLoader& load) {
    Linker k{host, load, {}};
    // Fresh ids start above every id the host defines or references (its timelines may place characters the
    // parser does not record, e.g. fonts, buttons or images of other formats).
    uint32_t top = 0;
    auto see = [&](uint32_t id) { top = std::max(top, id); };
    for (const auto& [id, s] : host.shapes) see(id);
    for (const auto& [id, s] : host.texts) see(id);
    for (const auto& [id, s] : host.images) see(id);
    for (const auto& [id, s] : host.subImages) see(id);
    for (const auto& [id, s] : host.fonts) see(id);
    for (const auto& [name, id] : host.exports) see(id);
    for (const auto& imp : host.imports)
        for (const auto& [id, n] : imp.symbols) see(id);
    auto seeSprite = [&](const SgfxSprite& sp) {
        for (const auto& fr : sp.frames)
            for (const auto& op : fr.ops)
                if (op.hasChar) see(op.character);
    };
    seeSprite(host.root);
    for (const auto& [id, s] : host.sprites) see(id), seeSprite(s);
    k.nextId = uint16_t(std::min<uint32_t>(top + 1, 0xFFFF));
    std::vector<Bytes> importedInit;
    std::vector<Linker::Source*> initSource;  // per imported init block
    for (const auto& imp : host.imports) {
        Linker::Source* src = k.Open(imp.url);
        for (const auto& [localId, name] : imp.symbols) {
            if (!src) {
                k.result.missing.push_back(imp.url + "#" + name + " (movie not found)");
                continue;
            }
            auto e = src->movie->exports.find(name);
            if (e == src->movie->exports.end()) {
                k.result.missing.push_back(imp.url + "#" + name + " (not exported)");
                continue;
            }
            k.Copy(*src, e->second, localId);
            host.exports[name] = localId;
            k.result.linked.push_back(imp.url + "#" + name + " -> " + std::to_string(localId));
        }
        if (src && !src->initDone) {  // the imported movie's classes (e.g. Gemini.KeyHelp.Core)
            src->initDone = true;
            importedInit.insert(importedInit.end(), src->movie->initActions.begin(), src->movie->initActions.end());
            initSource.insert(initSource.end(), src->movie->initActions.size(), src);
        }
    }
    // Export names are per movie: an imported block's Object.registerClass("btn1", ...) means the source's "btn1"
    // (now at its copied host id), not a host symbol of the same name.
    std::vector<std::map<std::string, uint16_t>> names;
    for (Linker::Source* src : initSource) {
        std::map<std::string, uint16_t> m;
        for (const auto& [name, id] : src->movie->exports)
            if (auto c = src->copied.find(id); c != src->copied.end()) m[name] = c->second;
        names.push_back(std::move(m));
    }
    host.initExports.resize(host.initActions.size());
    host.initActions.insert(host.initActions.begin(), importedInit.begin(), importedInit.end());
    host.initExports.insert(host.initExports.begin(), names.begin(), names.end());
    return k.result;
}

}  // namespace hw
