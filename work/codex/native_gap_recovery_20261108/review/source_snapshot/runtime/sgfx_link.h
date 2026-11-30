// ImportAssets resolution for the GFx movies: a movie's imported characters (e.g. the key-help bar imported from
// ../UI_keyhelp2/keyhelp2.swf) are copied from the source movie into the importing movie, as the Flash/GFx loader
// binds them at load time. Our own implementation.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "sgfx.h"

namespace hw {

struct SgfxLinkResult {
    std::vector<std::string> linked;   // "url#symbol -> id"
    std::vector<std::string> missing;  // imports that could not be resolved
    std::vector<std::pair<std::string, std::string>> images;  // (source archive, DDS file) now referenced by the host
};

// Loads the movie an import URL names (relative to the importing movie's archive); returns false if unavailable.
// archive receives the source archive file name, so its DDS files can be loaded.
using SgfxLoader = std::function<bool(const std::string& url, SgfxMovie& out, std::string& archive)>;

// Copies each imported symbol (and every shape, sprite, text, image and sub-image it references) into host under the
// import's local id; dependencies get fresh ids. The source movies' DoInitAction blocks (their classes) run before the
// host's, and their export names are added so Object.registerClass binds imported instances.
SgfxLinkResult LinkImports(SgfxMovie& host, const SgfxLoader& load);

// "../UI_keyhelp2/keyhelp2.swf" -> {"UI_keyhelp2.bres", "keyhelp2.sgfx"}; a bare name stays in `hostArchive`.
std::pair<std::string, std::string> ImportLocation(const std::string& url, const std::string& hostArchive);

}  // namespace hw
