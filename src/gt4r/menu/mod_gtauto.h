#pragma once

#include "formats/tex1.h"

#include <optional>
#include <string_view>

namespace gt3r::overlay { class Host; }

namespace gt4r::menu {
class Runtime;
struct LiveWidget;
enum class Key;

// The approved Lua mods' GT Auto items (RuntimeConfig::overlays): their buttons on GT Auto's page.
void gtauto_page(Runtime& rt);
// The workshop scene of a conversion, a picture at a time, and its keys (true: taken).
void gtauto_tick(Runtime& rt);
bool gtauto_key(Runtime& rt, Key key);
bool gtauto_activate(Runtime& rt, LiveWidget& page, LiveWidget& focus);
std::optional<gt3r::Tex1::Image> gtauto_icon_image(const gt3r::overlay::Host& host, std::string_view path);

} // namespace gt4r::menu
