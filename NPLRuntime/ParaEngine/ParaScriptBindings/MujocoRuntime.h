#pragma once
#include <mujoco/mujoco.h>

#ifdef _WIN32
#include "RobotRuntimeLibrary.h"
#include <stdexcept>

#ifndef NPL_MUJOCO_REQUIRES_AVX
#define NPL_MUJOCO_REQUIRES_AVX 1
#endif

// Resolve every required symbol before registering providers or creating
// models. A failed function-local static initializer can be retried safely.
namespace ParaScripting
{
	struct MujocoRuntime
	{
		static const MujocoRuntime& Get()
		{
			static const MujocoRuntime functions;
			return functions;
		}

#define NPL_MJ_SYMBOLS(X) \
		X(mj_compile) \
		X(mj_contactForce) \
		X(mj_copyData) \
		X(mj_copySpec) \
		X(mj_deleteData) \
		X(mj_deleteModel) \
		X(mj_deleteSpec) \
		X(mj_forward) \
		X(mj_getState) \
		X(mj_id2name) \
		X(mj_makeData) \
		X(mj_name2id) \
		X(mj_parseXML) \
		X(mj_ray) \
		X(mj_resetData) \
		X(mj_setState) \
		X(mj_stateSize) \
		X(mj_step) \
		X(mj_version) \
		X(mjp_defaultResourceProvider) \
		X(mjp_registerResourceProvider) \
		X(mjs_addGeom) \
		X(mjs_addPair) \
		X(mjs_asGeom) \
		X(mjs_findBody) \
		X(mjs_findElement) \
		X(mjs_getError) \
		X(mjs_setName) \
		X(mjs_setString) \
		X(mju_copy) \
		X(mju_cross) \
		X(mju_mat2Quat) \
		X(mju_norm3) \
		X(mju_quat2Mat) \
		X(mju_unit4) \
		X(mju_zero)

#define NPL_MJ_DECLARE(name) decltype(&::name) name;
		NPL_MJ_SYMBOLS(NPL_MJ_DECLARE)
#undef NPL_MJ_DECLARE

	private:
		MujocoRuntime()
		{
			RobotRuntimeLibrary module("mujoco", NPL_MUJOCO_REQUIRES_AVX != 0);
#define NPL_MJ_BIND(name) name = reinterpret_cast<decltype(name)>(module.Require(#name));
			NPL_MJ_SYMBOLS(NPL_MJ_BIND)
#undef NPL_MJ_BIND
#undef NPL_MJ_SYMBOLS
			if (mj_version() != mjVERSION_HEADER)
				throw std::runtime_error("MuJoCo DLL version does not match the build headers");
			module.KeepLoaded();
		}
	};
}
#define NPL_MJ(name) ::ParaScripting::MujocoRuntime::Get().name
#else
#define NPL_MJ(name) name
#endif
