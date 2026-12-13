#include "ParaEngine.h"
#include "ParaScriptBindings/ParaScriptingGlobal.h"
#include "luabind/luabind.hpp"
#include "NPLRuntime.h"
#include "NPL/NPLHelper.h"
#include "NPLScriptingState.h"
#include "../napi/ParaEngineHelper.h"
#include <mutex>
#include <memory>

namespace
{
    std::mutex pickerMutex;
    napi_threadsafe_function picker = nullptr;
    const char* const callbackFile = "(gl)script/ide/PlatformBridge/LuaCallbackHandler.lua";

    void finish(int id, const std::string& path, bool failed)
    {
        std::string msg = "msg={_callbackIdx=" + std::to_string(id) + ",filepath=";
        NPL::NPLHelper::EncodeStringInQuotation(msg, (int)msg.size(), path);
        msg += failed ? ",error=true}" : "}";
        auto runtime = NPL::CNPLRuntime::GetInstance();
        runtime->NPL_Activate(runtime->GetMainRuntimeState(), callbackFile, msg.c_str());
    }

    void showPicker(napi_env env, napi_value, void*, void* data)
    {
        std::unique_ptr<int> id(static_cast<int*>(data));
        if (env && !ParaEngine::ParaEngineHelper::getInstance()->callArkTSMethod("openAudioDocument", std::to_string(*id)))
            finish(*id, "", true);
    }
}

namespace ParaEngine
{
    // NPL can request a document from the render thread. Open it on the ArkTS UI thread.
    void SetAudioPickerEnvironment(napi_env env)
    {
        std::lock_guard<std::mutex> guard(pickerMutex);
        if (picker)
            napi_release_threadsafe_function(picker, napi_tsfn_abort);
        picker = nullptr;
        if (env)
        {
            auto name = NAPIHelper::createString(env, "AudioDocument");
            napi_create_threadsafe_function(env, nullptr, nullptr, name, 0, 1, nullptr, nullptr,
                                            nullptr, showPicker, &picker);
        }
    }

    napi_value AudioDocumentResult(napi_env env, napi_callback_info info)
    {
        size_t count = 3;
        napi_value args[3];
        if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) == napi_ok && count == 3)
            finish(NAPIHelper::getInt32(env, args[0]), NAPIHelper::getString(env, args[1]),
                   NAPIHelper::getBoolean(env, args[2]));
        return NAPIHelper::createUndefined(env);
    }
}

namespace ParaScripting
{
    using namespace luabind;

    bool ParaGlobal::OpenFileDialog(const object& inout)
    {
        if (type(inout) != LUA_TTABLE || type(inout["filter"]) != LUA_TSTRING ||
            std::string(object_cast<const char*>(inout["filter"])) != "audio/*" ||
            type(inout["callback_id"]) != LUA_TNUMBER || type(inout["activate_file"]) != LUA_TSTRING ||
            std::string(object_cast<const char*>(inout["activate_file"])) != callbackFile)
            return false;
        std::lock_guard<std::mutex> guard(pickerMutex);
        std::unique_ptr<int> id(new int(object_cast<int>(inout["callback_id"])));
        if (!picker || napi_call_threadsafe_function(picker, id.get(), napi_tsfn_nonblocking) != napi_ok)
        {
            inout["error"] = true;
            return false;
        }
        id.release();
        inout["async"] = true;
        return true;
    }
}
