// Windows x86/x64 NPL entry for the standalone CAD plug-in.
#include "PEtypes.h"
#include "INPLRuntimeState.h"
#include "NPLInterface.hpp"
#include "NplOceScripting.h"

namespace ParaEngine { class ClassDescriptor; }

extern "C" {
__declspec(dllexport) const char* LibDescription() { return sizeof(void*) == 8 ? "ParaEngine NplOce x64" : "ParaEngine NplOce x86"; }
__declspec(dllexport) unsigned long LibVersion() { return 1; }
__declspec(dllexport) int LibNumberClasses() { return 0; }
__declspec(dllexport) ParaEngine::ClassDescriptor* LibClassDesc(int) { return nullptr; }
__declspec(dllexport) void LibInit() {}

__declspec(dllexport) int LibActivate(int type, void* data)
{
    if (type != ParaEngine::PluginActType_STATE || !data)
        return -1;

    auto* state = static_cast<NPL::INPLRuntimeState*>(data);
    // The legacy activation message carries an address as a number and the old
    // DLL reads it as an int. Resolve the calling NPL state at full pointer width.
    using GetState = void* (*)(const char*);
    HMODULE engine = GetModuleHandleW(L"ParaEngineClient.dll");
    if (!engine)
        engine = GetModuleHandleW(nullptr);
    const auto getState = reinterpret_cast<GetState>(GetProcAddress(engine, "ParaGlobal_GetLuaState"));
    auto* L = getState ? static_cast<lua_State*>(getState(state->GetName().c_str())) : nullptr;
    if (!L || NplOceScripting::Register(L) != 1)
    {
        state->WriteLog("NplOce: cannot register the NPL state.\n");
        return -1;
    }

    const char* message = state->GetCurrentMsg();
    if (!message || !*message)
        return 0;

    auto msg = NPLInterface::NPLHelper::MsgStringToNPLTable(message, state->GetCurrentMsgLength());
    const std::string callback = msg["callback"];
    if (!callback.empty())
        return state->activate(callback.c_str(), "msg={successful=true}") == 0 ? 0 : -1;
    return 0;
}
}
