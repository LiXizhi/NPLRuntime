#pragma once

struct lua_State;
namespace ParaEngine
{
namespace Scene3D
{
#ifdef NPLRUNTIME_SERVER
inline void Register(lua_State *)
{
}
inline void Clear()
{
}
inline void Invalidate()
{
}
inline void Advance(double, bool = true)
{
}
inline void Draw(bool, bool, bool = true)
{
}
inline void DrawBackground(bool = true)
{
}
#else
void Register(lua_State *);
void Clear();
void Invalidate();
void Advance(double seconds, bool primaryViewport = true);
void Draw(bool shadow, bool transparent, bool primaryViewport = true);
void DrawBackground(bool primaryViewport = true);
#endif
} // namespace Scene3D
} // namespace ParaEngine
