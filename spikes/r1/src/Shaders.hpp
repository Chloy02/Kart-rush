#pragma once

// GLSL sources embedded at build time from src/shaders (cmake/EmbedShaders.cmake).
namespace r1::shaders {

extern const char* const depth_frag;
extern const char* const depth_vert;
extern const char* const depth_inst_vert;
extern const char* const fxaa_frag;
extern const char* const lit_frag;
extern const char* const lit_vert;
extern const char* const lit_inst_vert;
extern const char* const particle_frag;
extern const char* const particle_vert;
extern const char* const post_vert;

} // namespace r1::shaders
