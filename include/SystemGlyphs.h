#pragma once

// Keep a small, shared region of the GPU atlas for the Vita's CJK fonts.
namespace SystemGlyphs {
// Books the region before the atlas is built, and returns its rectangle; or
// takes the one of an atlas read back from the memory card (FontCache.h).
int reserve();
void reserved(int rect);
// True while the character is on its way.
bool request(unsigned int codepoint);
// Between frames: sends what was asked to a worker, and takes what it drew.
// True when a glyph came in.
bool update();
void shutdown();
}  // namespace SystemGlyphs
