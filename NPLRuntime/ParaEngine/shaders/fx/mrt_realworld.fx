// Separate lazy variant. Stock blocks never interpolate detail positions
// or run the procedural material path.
#define REALWORLD_DETAIL 1
float4 realWorldSun : sunvector;
#include "mrt_blocks.fx"
#include "realworld_paint.h"
#include "realworld_detail.h"
