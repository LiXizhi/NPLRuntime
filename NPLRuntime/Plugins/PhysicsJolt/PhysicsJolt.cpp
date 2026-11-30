//-----------------------------------------------------------------------------
// Class:	ParaEngine Jolt Physics wrapper DLL / static plugin descriptor
// Company: ParaEngine
// Date:	2026.11.30
//-----------------------------------------------------------------------------
#include "JoltPhysicsWorld.h"
#include "PluginAPI.h"

using namespace ParaEngine;

#ifdef WIN32
#define CORE_EXPORT_DECL __declspec(dllexport)
#else
#define CORE_EXPORT_DECL
#endif

ClassDescriptor* PhysicsJolt_GetClassDesc();
typedef ClassDescriptor* (*GetClassDescMethod)();

#define PhysicsJolt_CLASS_ID Class_ID(0x5a7e91c4, 0x3b82d0ef)

namespace ParaEngine
{
	class CPhysicsJoltClassDesc : public ClassDescriptor
	{
	public:
		void* Create(bool /*loading*/ = FALSE) override
		{
			return new ParaEngine::JoltPhysics::CJoltPhysicsWorld();
		}

		const char* ClassName() override
		{
			return "IParaPhysics";
		}

		SClass_ID SuperClassID() override
		{
			return OBJECT_MODIFIER_CLASS_ID;
		}

		Class_ID ClassID() override
		{
			return PhysicsJolt_CLASS_ID;
		}

		const char* Category() override
		{
			return "Physics";
		}

		const char* InternalName()
		{
			return "PhysicsJolt";
		}

		HINSTANCE HInstance()
		{
			return Instance;
		}
		static HINSTANCE Instance;
	};
	HINSTANCE CPhysicsJoltClassDesc::Instance = NULL;
}

ClassDescriptor* PhysicsJolt_GetClassDesc()
{
	static CPhysicsJoltClassDesc Desc;
	return &Desc;
}

#if !defined(PHYSICS_STATICLIB)
#ifdef __cplusplus
extern "C" {
#endif
	CORE_EXPORT_DECL const char* LibDescription();
	CORE_EXPORT_DECL int LibNumberClasses();
	CORE_EXPORT_DECL unsigned long LibVersion();
	CORE_EXPORT_DECL ParaEngine::ClassDescriptor* LibClassDesc(int i);
	CORE_EXPORT_DECL void LibInit();
	CORE_EXPORT_DECL void LibActivate(int nType, void* pVoid);
#ifdef __cplusplus
}
#endif

static GetClassDescMethod s_JoltPlugins[] =
{
	PhysicsJolt_GetClassDesc,
};

CORE_EXPORT_DECL const char* LibDescription()
{
	return "ParaEngine Physics Lib using Jolt Physics v5.7.0";
}

CORE_EXPORT_DECL unsigned long LibVersion()
{
	return 1;
}

CORE_EXPORT_DECL int LibNumberClasses()
{
	return (int)(sizeof(s_JoltPlugins) / sizeof(s_JoltPlugins[0]));
}

CORE_EXPORT_DECL ClassDescriptor* LibClassDesc(int i)
{
	if (i >= 0 && i < LibNumberClasses() && s_JoltPlugins[i])
		return s_JoltPlugins[i]();
	return NULL;
}

CORE_EXPORT_DECL void LibInit()
{
}

CORE_EXPORT_DECL void LibActivate(int /*nType*/, void* /*pVoid*/)
{
}

#ifdef WIN32
BOOL WINAPI DllMain(HINSTANCE hinstDLL, ULONG /*fdwReason*/, LPVOID /*lpvReserved*/)
{
	CPhysicsJoltClassDesc::Instance = hinstDLL;
	return TRUE;
}
#else
void __attribute__((constructor)) DllMain()
{
}
#endif

#endif
