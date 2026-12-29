#pragma once

namespace king::gfx
{

// Whether laying down depth before shading pays off. Tile based GPUs already shade only
// what ends up visible.
#ifdef _WIN32
inline bool NeedsDepthFirst() { return true; }
#else
bool NeedsDepthFirst();
#endif

} // namespace king::gfx
