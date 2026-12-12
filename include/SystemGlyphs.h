#pragma once

// Keep a small, shared region of the GPU atlas for the Vita's CJK fonts.
namespace SystemGlyphs {
void reserve();
void request(unsigned int codepoint);
void update();
void shutdown();
}  // namespace SystemGlyphs
