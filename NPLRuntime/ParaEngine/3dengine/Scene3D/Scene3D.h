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
inline void Advance(double)
{
}
inline void Draw(bool, bool)
{
}
#else
void Register(lua_State *);
void Clear();
void Invalidate();
void Advance(double seconds);
void Draw(bool shadow, bool transparent);
#endif
} // namespace Scene3D
} // namespace ParaEngine
