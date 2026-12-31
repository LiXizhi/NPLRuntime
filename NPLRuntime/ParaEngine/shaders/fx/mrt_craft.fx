// Opt-in block style, compiled and loaded only when selected.
#define REALWORLD_DETAIL 1
#define STYLE_CRAFT 1
float4 realWorldSun : sunvector;
#include "mrt_blocks.fx"
#define DetailSurface RealWorldSurface
#define DetailCutout RealWorldCutout
#define DetailShadow RealWorldShadow
#define MeadowMotion RealWorldMotion
#include "realworld_paint.h"
#include "realworld_detail.h"
#undef DetailSurface
#undef DetailCutout
#undef DetailShadow
#undef MeadowMotion
#include "style_detail.h"
