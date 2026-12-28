// Opt-in block style, compiled and loaded only when selected.
#define REALWORLD_DETAIL 1
#define STYLE_CRAFT 1
float4 realWorldSun : sunvector;
#include "mrt_blocks.fx"
// Level 9_3 uses the existing low-cost surface and cutout shaders.
#ifndef PARA_FL_9_3
#define DetailSurface RealWorldSurface
#define DetailCutout RealWorldCutout
#define DetailShadow RealWorldShadow
#define MeadowMotion RealWorldMotion
#endif
#include "realworld_paint.h"
#include "realworld_detail.h"
#ifndef PARA_FL_9_3
#undef DetailSurface
#undef DetailCutout
#undef DetailShadow
#undef MeadowMotion
#include "style_detail.h"
#endif
