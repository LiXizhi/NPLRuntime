//-----------------------------------------------------------------------------
// Class:	NPL in the scripting interface
// Authors:	Li,Xizhi
// Emails:	LiXizhi@yeah.net
// Date:	2004.4
// Revised: 2005.4, 2007.2
// Desc: partially cross platformed. 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "IParaEngineApp.h"

extern "C"
{
#include "lua.h"
}
#include <luabind/luabind.hpp>
#include <luabind/object.hpp>
using namespace luabind;

#include "NPLRuntime.h"
#include "NPLNetServer.h"
#include "NPLNetUDPServer.h"
#include "NPLUDPRoute.h"
#include "NPLHelper.h"
#include "NPLCompiler.h"
#include "ParaScriptingNPL.h"
#include "ParaScriptingGlobal.h"
#include "Framework/Common/Helper/EditorHelper.h"
#include "NPLNetClient.h"
#include "util/HttpUtility.h"
#include "util/StringHelper.h"
// #define USE_TINY_JSON
#ifdef USE_TINY_JSON
#include "util/tinyjson.hpp"
#elif defined USE_RAPID_JSON
#include "external/json/rapidjson.h"
#include "external/json/document.h"

#else
#include "json/json.h"
#endif
#include "UrlLoaders.h"
#include "AsyncLoader.h"
#include "EventsCenter.h"
#include "NPLHelper.h"
#include "ParaScriptingIO.h"
#include "zlib.h"
#include <climits>
#ifdef _WIN32
#include <atomic>
#include <memory>
#include <thread>
#endif

#include "memdebug.h"

/**@def CHUNK is simply the buffer size for feeding data to and pulling data from the zlib routines.
Larger buffer sizes would be more efficient, especially for inflate(). If the memory is available,
buffers sizes on the order of 128K or 256K bytes should be used. */
#define NPL_ZLIB_CHUNK 32768

namespace ParaScripting
{

	// only used in NPL::GetStats
	struct NPL_GetNidsStr_Iterator : public NPL::CNPLConnectionManager::NPLConnectionCallBack
	{
	public:
		NPL_GetNidsStr_Iterator() { m_nids_str.reserve(500); }

		virtual int DoCallBack(const NPL::NPLConnection_ptr& c)
		{
			if (c->IsAuthenticated())
			{
				const std::string& sNid = c->GetNID();
				if (!sNid.empty())
				{
					m_nids_str += sNid;
					m_nids_str += ",";
				}
			}
			return 0;
		};
		const std::string& ToString() { return m_nids_str; }

	private:
		std::string m_nids_str;
	};

	// only used in NPL::GetStats
	struct NPL_GetNidsArray_Iterator : public NPL::CNPLConnectionManager::NPLConnectionCallBack
	{
	public:
		NPL_GetNidsArray_Iterator(luabind::object& nids_array) :m_nids_array(nids_array), m_nCount(0) {}

		virtual int DoCallBack(const NPL::NPLConnection_ptr& c)
		{
			if (c->IsAuthenticated())
			{
				const std::string& sNid = c->GetNID();
				if (!sNid.empty())
				{
					++m_nCount;
					m_nids_array[m_nCount] = sNid;
				}
			}
			return 0;
		};

		luabind::object& GetNidArray() { return m_nids_array; }
	private:
		luabind::object& m_nids_array;
		int m_nCount;
	};

	//////////////////////////////////////////////////////////////////////////
	//
	// NPL 
	//
	//////////////////////////////////////////////////////////////////////////
	int CNPL::activate_(const char* strNPLFileName, const char* sCode, int channel, int priority, int reliability)
	{
		return NPL::CNPLRuntime::GetInstance()->NPL_Activate(NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState(), strNPLFileName, sCode, 0, channel, priority, reliability);
	}

	int CNPL::activate2_(const char* strNPLFileName, const char* sCode)
	{
		int channel = NPL::CNPLRuntime::GetInstance()->NPL_GetDefaultChannel();
		int priority = NPL::MEDIUM_PRIORITY;
		int reliability = NPL::RELIABLE_ORDERED;
		return NPL::CNPLRuntime::GetInstance()->NPL_Activate(NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState(), strNPLFileName, sCode, 0, channel, priority, reliability);
	}

	int CNPL::activate(const object& strNPLFileName, const object& input)
	{
		int channel = NPL::CNPLRuntime::GetInstance()->NPL_GetDefaultChannel();
		int priority = NPL::MEDIUM_PRIORITY;
		int reliability = NPL::RELIABLE_ORDERED;
		NPL::CNPLRuntime::GetInstance()->NPL_GetChannelProperty(channel, &priority, &reliability);
		return activate5(strNPLFileName, input, channel, priority, reliability);
	}

	int CNPL::activate1(const object& strNPLFileName)
	{
		const char* sNPLFileName = NULL;

		int nType = type(strNPLFileName);
		if (nType == LUA_TSTRING)
		{
			// arbitrary code is allowed in sCode
			sNPLFileName = object_cast<const char*>(strNPLFileName);
		}
		return NPL::CNPLRuntime::GetInstance()->NPL_Activate(NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(strNPLFileName),
			sNPLFileName);
	}

	int CNPL::activate3(const object& strNPLFileName, const object& input, int channel)
	{
		int priority = NPL::MEDIUM_PRIORITY;
		int reliability = NPL::RELIABLE_ORDERED;
		NPL::CNPLRuntime::GetInstance()->NPL_GetChannelProperty(channel, &priority, &reliability);
		return activate5(strNPLFileName, input, channel, priority, reliability);
	}
	int CNPL::activate5(const object& strNPLFileName, const object& input, int channel, int priority, int reliability)
	{
		// when sending a message, no serious validation(security) is performed. It is generally considered the receiver's job.
		StringBuilder sCode;
		const char* sNPLFileName = NULL;

		int nType = type(strNPLFileName);
		if (nType == LUA_TSTRING)
		{
			// arbitrary code is allowed in sCode
			sNPLFileName = object_cast<const char*>(strNPLFileName);
		}

		nType = type(input);
		if (nType == LUA_TSTRING)
		{
			// arbitrary code is allowed in sCode
			int nSize = 0;
			const char* pStr = NPL::NPLHelper::LuaObjectToString(input, &nSize);
			sCode.append(pStr, nSize);
		}
		else
		{
			// reserve some space for average code size.
			sCode.reserve(100);

			// encode the table or variables in to the "msg" variable and serialize in to sCode string.
			// it is the receiver's responsibility to validate the scode according to its source.
			NPL::NPLHelper::SerializeToSCode("msg", input, sCode);
		}

		return NPL::CNPLRuntime::GetInstance()->NPL_Activate(NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(strNPLFileName),
			sNPLFileName, sCode.c_str(), (int)sCode.size(), channel, priority, reliability);
	}

	namespace
	{
		bool ClonePureLuaValueToStack(lua_State* L, int srcIdx, int depth)
		{
			if (depth > 12 || !lua_checkstack(L, 6))
				return false;
			const int absIdx = (srcIdx > 0 || srcIdx <= LUA_REGISTRYINDEX) ? srcIdx : (lua_gettop(L) + srcIdx + 1);
			const int valType = lua_type(L, absIdx);
			switch (valType)
			{
			case LUA_TNIL:
			case LUA_TNONE:
				lua_pushnil(L);
				return true;
			case LUA_TBOOLEAN:
			case LUA_TNUMBER:
			case LUA_TSTRING:
				lua_pushvalue(L, absIdx);
				return true;
			case LUA_TTABLE:
			{
				lua_newtable(L);
				const int dstIdx = lua_gettop(L);
				lua_pushnil(L);
				while (lua_next(L, absIdx) != 0)
				{
					const int keyType = lua_type(L, -2);
					const int itemType = lua_type(L, -1);
					if (keyType == LUA_TSTRING || keyType == LUA_TNUMBER)
					{
						if (itemType == LUA_TBOOLEAN || itemType == LUA_TNUMBER || itemType == LUA_TSTRING)
						{
							lua_pushvalue(L, -2);
							lua_pushvalue(L, -2);
							lua_rawset(L, dstIdx);
						}
						else if (itemType == LUA_TTABLE)
						{
							if (!ClonePureLuaValueToStack(L, lua_gettop(L), depth + 1))
							{
								lua_pop(L, 3); // value, key, dst table
								return false;
							}
							lua_pushvalue(L, -3); // key
							lua_insert(L, -2);    // key before cloned table
							lua_rawset(L, dstIdx);
						}
					}
					lua_pop(L, 1); // pop value, keep key for lua_next
				}
				return true;
			}
			default:
				lua_pushnil(L);
				return true;
			}
		}
	}

	void CNPL::call(const object& strNPLFileName, const object& input)
	{
		string sCode;
		const char* sNPLFileName = NULL;

		int nType = type(strNPLFileName);
		if (nType == LUA_TSTRING)
		{
			// arbitrary code is allowed in sCode
			sNPLFileName = object_cast<const char*>(strNPLFileName);
		}

		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(strNPLFileName);
		if (runtime_state.get() == 0)
			return;

		NPL::NPLFileName filename(sNPLFileName);
		nType = type(input);

		lua_State* L = strNPLFileName.interpreter();
		const size_t relLen = filename.sRelativePath.size();
		const bool isLuaTarget = relLen > 4 && filename.sRelativePath[relLen - 4] == '.' &&
			((filename.sRelativePath[relLen - 3] == 'l' && filename.sRelativePath[relLen - 2] == 'u' && filename.sRelativePath[relLen - 1] == 'a') ||
			 (filename.sRelativePath[relLen - 3] == 'n' && filename.sRelativePath[relLen - 2] == 'p' && filename.sRelativePath[relLen - 1] == 'l'));

		if (nType != LUA_TSTRING && isLuaTarget && L != NULL && runtime_state->GetLuaState() == L)
		{
			runtime_state->LoadFile_any(filename.sRelativePath, false, L, true);
			const int savedTop = lua_gettop(L);
			if (nType == LUA_TNIL || nType == LUA_TNONE)
			{
				lua_pushnil(L);
				lua_setglobal(L, "msg");
				lua_settop(L, savedTop);
				runtime_state->ActivateFile_any(filename.sRelativePath, nullptr, 0);
				return;
			}
			input.push(L);
			if (ClonePureLuaValueToStack(L, savedTop + 1, 0))
			{
				lua_setglobal(L, "msg");
				lua_settop(L, savedTop);
				runtime_state->ActivateFile_any(filename.sRelativePath, nullptr, 0);
				return;
			}
			lua_settop(L, savedTop);
		}

		if (nType == LUA_TSTRING)
		{
			// arbitrary code is allowed in sCode
			sCode = object_cast<const char*>(input);
		}
		else
		{
			// reserve some space for average code size.
			sCode.reserve(100);
			// encode the table or variables in to the "msg" variable and serialize in to sCode string.
			// it is the receiver's responsibility to validate the scode according to its source.
			NPL::NPLHelper::SerializeToSCode("msg", input, sCode);
		}

		runtime_state->LoadFile_any(filename.sRelativePath, false, L, true);
		runtime_state->ActivateFile_any(filename.sRelativePath, sCode.c_str(), (int)sCode.size());
	}

	void CNPL::call_(const char* strNPLFileName, const char* sCode)
	{
		NPL::NPLFileName filename(strNPLFileName);
		NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState()->ActivateFile_any(filename.sRelativePath, sCode);
	}

	void CNPL::this_(const object& funcActivate)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(funcActivate);
		if (runtime_state.get() != 0)
		{
			runtime_state->BindFileActivateFunc(funcActivate, runtime_state->GetFileName());
		}
	}

	void CNPL::this2_(const object& funcActivate, const object& params)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(funcActivate);
		if (runtime_state.get() != 0)
		{
			std::string filename;
			if (type(params) == LUA_TTABLE)
			{
				int nPreemptiveCount = 0;
				int nMsgQueueSize = -1;
				bool bClearMessage = false;
				for (luabind::iterator itCur(params), itEnd; itCur != itEnd; ++itCur)
				{
					// we only serialize item with a string key
					const object& key = itCur.key();
					const object& input = *itCur;
					if (type(key) == LUA_TSTRING)
					{
						std::string sKey = object_cast<std::string>(key);

						if (type(input) == LUA_TNUMBER)
						{
							int value = object_cast<int>(input);
							if (sKey == "PreemptiveCount")
							{
								nPreemptiveCount = value;
							}
							else if (sKey == "MsgQueueSize")
							{
								nMsgQueueSize = value;
							}
						}
						else if (type(input) == LUA_TSTRING)
						{
							const char* sValue = object_cast<const char*>(input);
							if (sKey == "filename" || sKey == "name") {
								filename = sValue;
							}
						}
						else if (sKey == "clear")
						{
							bClearMessage = true;
						}
					}
				}
				if (filename.empty())
					filename = runtime_state->GetFileName();
				auto pFileState = runtime_state->GetNeuronFileState(filename);
				if (pFileState)
				{
					if (nPreemptiveCount > 0)
						pFileState->SetPreemptiveInstructionCount(nPreemptiveCount);
					if (nMsgQueueSize > 0)
						pFileState->SetMaxQueueSize(nMsgQueueSize);
					if (bClearMessage)
						pFileState->ClearMessage();
				}
			}
			runtime_state->BindFileActivateFunc(funcActivate, filename);
		}
	}

	ParaAttributeObject CNPL::GetAttributeObject()
	{
		return ParaAttributeObject((IAttributeFields*)(NPL::CNPLRuntime::GetInstance()));
	}

	void CNPL::load(const object& filePath, bool bReload)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(filePath);
		if (runtime_state.get() != 0)
		{
			int nType = type(filePath);
			if (nType == LUA_TSTRING)
			{
				NPL::NPLFileName filename(object_cast<const char*>(filePath));
				runtime_state->LoadFile_any(filename.sRelativePath, bReload, filePath.interpreter());
			}
		}
	}

	void CNPL::load_(const char* filePath, bool bReload)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_LoadFile(NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState(), filePath, bReload);
	}

	void CNPL::load1(const object& filePath)
	{
		CNPL::load(filePath, false);
	}

	int CNPL::export_(lua_State* L)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaState(L);
		if (runtime_state.get() != 0)
		{
			return runtime_state->NPL_export(L);
		}
		return 0;
	}

	const char* CNPL::GetFileName(lua_State* L)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaState(L);
		if (runtime_state.get() != 0)
		{
			return runtime_state->GetCurrentFileName(L);
		}
		return 0;
	}

	void CNPL::EnableNetwork(bool bEnable, const char* CenterName, const char* password)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_EnableNetwork(bEnable, CenterName, password);
	}

	void CNPL::AddDNSRecord(const char* sDNSName, const char* sAddress)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_AddDNSRecord(sDNSName, sAddress);
	}

	std::string CNPL::GetExternalIP()
	{
		return NPL::CNPLRuntime::GetInstance()->GetNetServer()->GetExternalIP();
	}

	bool CNPL::SetTimer(const object& nIDEvent, float fElapse, const object& strNPLFileName)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(nIDEvent);
		if (runtime_state.get() != 0)
		{
			int nID = 0;
			if (type(nIDEvent) == LUA_TNUMBER)
				nID = object_cast<int>(nIDEvent);

			if (type(strNPLFileName) == LUA_TSTRING)
			{
				return NPL::CNPLRuntime::GetInstance()->NPL_SetTimer(runtime_state, nID, fElapse, object_cast<const char*>(strNPLFileName));
			}
		}
		return false;
	}

	bool CNPL::ChangeTimer(const object& nIDEvent, int dueTime, int period)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(nIDEvent);
		if (runtime_state.get() != 0)
		{
			int nID = 0;
			if (type(nIDEvent) == LUA_TNUMBER)
				nID = object_cast<int>(nIDEvent);
			return NPL::CNPLRuntime::GetInstance()->NPL_ChangeTimer(runtime_state, nID, dueTime, period);
		}
		return false;
	}

	bool CNPL::KillTimer(const object& nIDEvent)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(nIDEvent);
		if (runtime_state.get() != 0)
		{
			int nID = 0;
			if (type(nIDEvent) == LUA_TNUMBER)
				nID = object_cast<int>(nIDEvent);
			return NPL::CNPLRuntime::GetInstance()->NPL_KillTimer(runtime_state, nID);
		}
		return false;
	}

	void CNPL::DoString(const object& sCode)
	{
		DoString2(sCode, NULL);
	}

	void CNPL::DoString2(const object& sCode, const char* sFilename)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(sCode);
		if (runtime_state.get() != 0)
		{
			int nType = type(sCode);
			if (nType == LUA_TSTRING)
			{
				// arbitrary code is allowed in sCode, make sure DoString is called from authenticated code.
				int nSize = 0;
				const char* pStr = NPL::NPLHelper::LuaObjectToString(sCode, &nSize);
				runtime_state->DoString(pStr, nSize, sFilename, false);
			}
		}
	}

	void CNPL::DoString_(const char* sCode)
	{
		// check for security?
		NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState()->DoString(sCode, (int)strlen(sCode));
	}

	const string& CNPL::SerializeToSCode2(const char* sStorageVar, const object& input, bool sort)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(input);
		if (runtime_state.get() != 0)
		{
			std::string& sCode = runtime_state->GetStringBuffer(0);
			sCode.clear();
			NPL::NPLHelper::SerializeToSCode(sStorageVar, input, sCode, 0, nullptr, sort);
			return sCode;
		}
		else
		{
			return CGlobals::GetString();
		}
	}

	const string& CNPL::SerializeToSCode(const char* sStorageVar, const object& input)
	{
		return SerializeToSCode2(sStorageVar, input, false);
	}

	bool CNPL::IsSCodePureData(const char* sCode)
	{
		return NPL::NPLHelper::IsSCodePureData(sCode);
	}

	bool CNPL::IsPureData(const char* sCode)
	{
		return NPL::NPLHelper::IsPureData(sCode);
	}

	bool CNPL::IsPureTable(const char* sCode)
	{
		return NPL::NPLHelper::IsPureTable(sCode);
	}

	const char* CNPL::GetSourceName()
	{
		return NPL::CNPLRuntime::GetInstance()->NPL_GetSourceName().c_str();
	}

	void CNPL::SetSourceName(const char* sName)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_SetSourceName(sName);
	}

	void CNPL::SetDefaultChannel(int channel_ID)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_SetDefaultChannel(channel_ID);
	}

	int CNPL::GetDefaultChannel()
	{
		return NPL::CNPLRuntime::GetInstance()->NPL_GetDefaultChannel();
	}

	void CNPL::SetChannelProperty(int channel_ID, int priority, int reliability)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_SetChannelProperty(channel_ID, priority, reliability);
	}

	void CNPL::ResetChannelProperties()
	{
		NPL::CNPLRuntime::GetInstance()->NPL_ResetChannelProperties();

	}

	void CNPL::GetChannelProperty(int channel_ID, int* priority, int* reliability)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_GetChannelProperty(channel_ID, priority, reliability);
	}

	void CNPL::RegisterWSCallBack(const char* sWebServiceFile, const char* sCode)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_RegisterWSCallBack(sWebServiceFile, sCode);
	}

	void CNPL::UnregisterWSCallBack(const char* sWebServiceFile)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_UnregisterWSCallBack(sWebServiceFile);
	}

	void CNPL::ShowWindow(bool bShow)
	{
		if (CGlobals::GetApp())
			CGlobals::GetApp()->ShowWindow(bShow);
	}

	void CNPL::AsyncDownload(const object& urlParams, const char* destFolder, const char* callbackScript, const char* DownloaderName)
	{
		// NPL::CNPLRuntime::GetInstance()->AsyncDownload(url, destFolder, callbackScript, DownloaderName);

		// we need to download from the web server.
		const char* url = NULL;
		bool needResume = false;
		bool needDataStreaming = false;
		std::string signalVariable;

		if (type(urlParams) == LUA_TTABLE)
		{
			if (type(urlParams["url"]) == LUA_TSTRING) {
				url = object_cast<const char*>(urlParams["url"]);
			}
			if (type(urlParams["needResume"]) == LUA_TBOOLEAN) {
				needResume = object_cast<bool>(urlParams["needResume"]);
			}
			if (type(urlParams["dataStreaming"]) == LUA_TBOOLEAN) {
				needDataStreaming = object_cast<bool>(urlParams["dataStreaming"]);
			}
			if (type(urlParams["signalVariable"]) == LUA_TSTRING) {
				signalVariable = object_cast<const char*>(urlParams["signalVariable"]);
			}
		}
		else if (type(urlParams) == LUA_TSTRING)
		{
			url = object_cast<const char*>(urlParams);
		}

		if (url == NULL || url[0] == '\0')
			return;

		using namespace ParaEngine;
		CAsyncLoader* pAsyncLoader = &(CAsyncLoader::GetSingleton());
		string sTmp = string("NPL.AsyncDownload Started:") + string(url) + "\n";
		pAsyncLoader->log(sTmp);
		CUrlLoader* pLoader = new CUrlLoader();
		CUrlProcessor* pProcessor = new CUrlProcessor();

		pLoader->SetUrl(url);
		pProcessor->SetUrl(url);
		pProcessor->SetScriptCallback(callbackScript);
		pProcessor->SetSaveToFile(destFolder);

		pProcessor->SetNeedResumeDownload(needResume);
		pProcessor->SetEnableDataStreaming(needDataStreaming);

		// add headers
		if (type(urlParams) == LUA_TTABLE)
		{
			auto progress = urlParams["progress"];
			if (type(progress) == LUA_TBOOLEAN)
				pProcessor->SetEnableProgressUpdate(object_cast<bool>(progress));

			auto request_timeout = urlParams["request_timeout"];
			if (type(request_timeout) == LUA_TNUMBER)
			{
				double value = object_cast<double>(request_timeout);
				pProcessor->SetTimeOut((int)value);
			}

			auto headers = urlParams["headers"];
			if (type(headers) == LUA_TTABLE)
			{
				for (luabind::iterator itCur(headers), itEnd; itCur != itEnd; ++itCur)
				{
					// we only serialize item with a string key
					const object& key = itCur.key();
					const object& input = *itCur;
					if (type(key) == LUA_TSTRING)
					{
						std::string sKey = object_cast<std::string>(key);
						if (type(input) == LUA_TSTRING)
						{
							std::string sValue = object_cast<std::string>(input);
							if (sValue.empty()) {
								// remove the curl header 
								sValue = sKey + ":";
							}
							else {
								sValue = sKey + ": " + sValue;
							}
							pProcessor->AppendHTTPHeader(sValue.c_str());
						}
					}
					else if (type(key) == LUA_TNUMBER)
					{
						if (type(input) == LUA_TSTRING)
						{
							const char* headerText = object_cast<const char*>(input);
							pProcessor->AppendHTTPHeader(headerText);
						}
					}
				}
			}
		}

		if (!signalVariable.empty() && pProcessor)
		{
			auto signal = std::make_shared<AbortController>(signalVariable.c_str());
			pProcessor->SetAbortController(signal);
		}

		if (pAsyncLoader->AddWorkItem(pLoader, pProcessor, NULL, NULL, ResourceRequestID_Asset) != S_OK)
		{
			string sTmp = string("NPL.AsyncDownload Failed:") + string(url) + "\n";
			pAsyncLoader->log(sTmp);
		}
	}

	void CNPL::CancelDownload(const char* DownloaderName)
	{
		NPL::CNPLRuntime::GetInstance()->CancelDownload(DownloaderName);
	}

	int CNPL::Download(const char* url, const char* destFolder, const char* callbackScript, const char* DownloaderName)
	{
		return NPL::CNPLRuntime::GetInstance()->Download(url, destFolder, callbackScript, DownloaderName);
	}

	void CNPL::Compile(const char* arguments)
	{
#ifdef USE_NPLCompiler
		string cmdLine = "\"script/bin/luac5.1.exe\" ";
		cmdLine += arguments;
		if (NPL::CNPLCompiler::Compile(cmdLine.c_str()) != S_OK)
		{
			OUTPUT_LOG("\nerror: Failed to compile with %s \n\n", arguments);
		}
#else
		OUTPUT_LOG("warning: NPL.Compile is obsoleted. Use the NPL script version instead \n");
#endif
		//ParaEngine::CEditorHelper::CreateProcess("script/bin/luac5.1.exe", arguments, true);
		//ParaEngine::CEditorHelper::ShellExecute("open", "script/bin/luac5.1.exe", arguments, NULL, 1);
	}

	bool CNPL::ChangeRequestPoolSize(const char* sPoolName, int nCount)
	{
		return NPL::CNPLRuntime::GetInstance()->ChangeRequestPoolSize(sPoolName, nCount);
	}

	bool CNPL::AppendURLRequest1(const object& urlParams, const char* sCallback, const object& sForm_, const char* sPoolName)
	{
		bool bSyncMode = sPoolName && strcmp(sPoolName, "self") == 0;
		bool needDataStreaming = false;
		const char* url = NULL;
		std::string signalVariable;

		if (type(urlParams) == LUA_TTABLE)
		{
			if (type(urlParams["url"]) == LUA_TSTRING) {
				url = object_cast<const char*>(urlParams["url"]);
			}
			if (type(urlParams["dataStreaming"]) == LUA_TBOOLEAN) {
				needDataStreaming = object_cast<bool>(urlParams["dataStreaming"]);
			}
			if (type(urlParams["signalVariable"]) == LUA_TSTRING) {
				signalVariable = object_cast<const char*>(urlParams["signalVariable"]);
			}
		}
		else if (type(urlParams) == LUA_TSTRING)
		{
			url = object_cast<const char*>(urlParams);
		}

		if (url == NULL || sCallback == NULL)
			return false;

		CAsyncLoader* pAsyncLoader = &(CAsyncLoader::GetSingleton());
		CUrlLoader* pLoader = new CUrlLoader();
		CUrlProcessor* pProcessor = new CUrlProcessor();

		object sForm(sForm_);
		// command line parameters
		while (url[0] == '-')
		{
			if (url[1] == 'I' && url[2] == ' ')
			{
				// "-I" to get headers only
				pProcessor->SetHeadersOnly();
				url += 3;
			}
		}

		// do not enable progress, if we are just downloading a simple url in plain text, use DownloadFile for large file based request. 
		pProcessor->SetEnableProgressUpdate(false);
		pProcessor->SetEnableDataStreaming(needDataStreaming);

		ParaEngine::CUrlBuilder urlBuilder;
		urlBuilder.SetBaseURL(url);

		// add headers
		if (type(urlParams) == LUA_TTABLE)
		{
			auto headers = urlParams["headers"];
			if (type(headers) == LUA_TTABLE)
			{
				for (luabind::iterator itCur(headers), itEnd; itCur != itEnd; ++itCur)
				{
					// we only serialize item with a string key
					const object& key = itCur.key();
					const object& input = *itCur;
					if (type(key) == LUA_TSTRING)
					{
						std::string sKey = object_cast<std::string>(key);
						if (type(input) == LUA_TSTRING)
						{
							std::string sValue = object_cast<std::string>(input);
							if (sValue.empty()) {
								// remove the curl header 
								sValue = sKey + ":";
							}
							else {
								sValue = sKey + ": " + sValue;
							}
							pProcessor->AppendHTTPHeader(sValue.c_str());
						}
					}
					else if (type(key) == LUA_TNUMBER)
					{
						if (type(input) == LUA_TSTRING)
						{
							const char* headerText = object_cast<const char*>(input);
							pProcessor->AppendHTTPHeader(headerText);
						}
					}
				}
			}
			auto postfields = urlParams["postfields"];
			if (type(postfields) == LUA_TSTRING)
			{
				std::string request_body = object_cast<std::string>(postfields);
				pProcessor->CopyRequestData(request_body.c_str(), request_body.size());
			}
			else
			{
				auto sForm_ = urlParams["form"];
				if (type(sForm_) == LUA_TTABLE)
				{
					sForm = sForm_;
				}
			}
			auto options = urlParams["options"];
			if (type(options) == LUA_TTABLE)
			{
				NPL::NPLHelper::LuaObjectToNPLObject(options, pProcessor->GetOptions());
			}
		}

		if (type(sForm) == LUA_TTABLE)
		{
			for (luabind::iterator itCur(sForm), itEnd; itCur != itEnd; ++itCur)
			{
				// we only serialize item with a string key
				const object& key = itCur.key();
				if (type(key) == LUA_TSTRING)
				{
					const char* sKey = object_cast<const char*>(key);
					const object& input = *itCur;
					switch (type(input))
					{
					case LUA_TNUMBER:
					{
						double value = object_cast<double>(input);

						if (strcmp(sKey, "request_timeout") == 0)
						{
							pProcessor->SetTimeOut((int)value);
						}
						else
						{
							char buff[40];
							// similar to "%.5f" but without trailing zeros. 
							ParaEngine::StringHelper::fast_dtoa(value, buff, 40, 5);
							pProcessor->AppendFormParam(sKey, buff);
						}
						break;
					}
					case LUA_TBOOLEAN:
					{
						bool bValue = object_cast<bool>(input);
						if (strcmp(sKey, "forbid_reuse") == 0)
						{
							pProcessor->SetForbidReuse(bValue);
						}
						else
						{
							pProcessor->AppendFormParam(sKey, bValue ? "true" : "false");
						}
						break;
					}
					case LUA_TSTRING:
					{
						pProcessor->AppendFormParam(sKey, object_cast<const char*>(input));
						break;
					}
					case LUA_TUSERDATA:
					{
						// this must be a CParaFile object. this is currently the only object supported. 
						try
						{
							ParaScripting::ParaFileObject file = object_cast<ParaScripting::ParaFileObject>(input);
							const char* pStr = file.GetBase64String();
							if (pStr)
							{
								pProcessor->AppendFormParam(sKey, pStr);
							}
							// TODO: LXZ: figure out a way to check user data type, instead of throwing exceptions
							// the following two may be possible ways, but I have not figured out how.

							//ParaScripting::ParaFileObject* pFile = (ParaScripting::ParaFileObject*)luaL_checkudata(input.interpreter(), 0, "ParaIO.ParaFileObject");

							//ParaScripting::ParaFileObject * pFile = object_cast<ParaScripting::ParaFileObject*>(input);
							//if(pFile)
							//{
							//	//OUTPUT_LOG("file name:%s\n", pFile->readline());
							//}
						}
						catch (...)
						{
							OUTPUT_LOG("warning: only ParaFileObject user type is supported in msg input. \n");
						}
						break;
					}
					case LUA_TTABLE:
					{
						/* for file.
						{name = {file="/tmp/test.txt",	type="text/plain"}}
						{name = {file="dummy.html",	data="<html><bold>bold</bold></html>", type="text/html"}}
						*/
						const char* file = NULL;
						const char* type_ = NULL;
						std::string data;
						for (luabind::iterator itCur1(input), itEnd1; itCur1 != itEnd1; ++itCur1)
						{
							const object& key = itCur1.key();
							if (type(key) == LUA_TSTRING)
							{
								const char* sKeyName = object_cast<const char*>(key);
								if (strcmp(sKeyName, "file") == 0)
								{
									file = object_cast<const char*>(*itCur1);
								}
								else if (strcmp(sKeyName, "data") == 0)
								{
									data = object_cast<std::string>(*itCur1);
								}
								else if (strcmp(sKeyName, "type") == 0)
								{
									type_ = object_cast<const char*>(*itCur1);
								}
							}
						}
						pProcessor->AppendFormParam(sKey, type_, file, data.c_str(), (int)data.size(), true);
						break;
					}
					}
				}
				else if (type(key) == LUA_TNUMBER)
				{
					int nKey = object_cast<int>(key);

					const object& input = *itCur;
					const char* sCode = NULL;
					switch (type(input))
					{
					case LUA_TNUMBER:
					{
						double value = object_cast<double>(input);
						char buff[40];
						ParaEngine::StringHelper::fast_dtoa(value, buff, 40, 5); // similar to "%.5f" but without trailing zeros. 
						sCode = buff;
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					case LUA_TBOOLEAN:
					{
						bool bValue = object_cast<bool>(input);
						sCode = bValue ? "true" : "false";
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					case LUA_TSTRING:
					{
						sCode = object_cast<const char*>(input);
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					}
				}
			}
		}

		pLoader->SetUrl(urlBuilder.ToString().c_str());
		pProcessor->SetUrl(urlBuilder.ToString().c_str());
		pProcessor->SetScriptCallback(sCallback);
		if (!signalVariable.empty())
		{
			auto signal = std::make_shared<AbortController>(signalVariable.c_str());
			pProcessor->SetAbortController(signal);
		}

		if (bSyncMode)
		{
			pProcessor->SetSyncCallbackMode(true);
			// sync mode in current thread. 
			if (SUCCEEDED(pLoader->Load()) &&
				SUCCEEDED(pLoader->Decompress(NULL, NULL)) &&
				SUCCEEDED(pProcessor->Process(NULL, NULL)) &&
				SUCCEEDED(pProcessor->LockDeviceObject()) &&
				SUCCEEDED(pProcessor->CopyToResource()) &&
				SUCCEEDED(pProcessor->UnLockDeviceObject()))
			{
			}
			else
			{
				pProcessor->SetResourceError();
			}
			pProcessor->Destroy();
			pLoader->Destroy();

			SAFE_DELETE(pLoader);
			SAFE_DELETE(pProcessor);
			return true;
		}
		else
		{
			// async mode. 
			return (pAsyncLoader->AddWorkItem(pLoader, pProcessor, NULL, NULL, ResourceRequestID_Web) == S_OK);
		}
	}

	string CNPL::EncodeURLQuery(const char* baseUrl, const object& sParams)
	{
		ParaEngine::CUrlBuilder urlBuilder;

		if (baseUrl)
			urlBuilder.SetBaseURL(baseUrl);

		if (type(sParams) == LUA_TTABLE)
		{
			for (luabind::iterator itCur(sParams), itEnd; itCur != itEnd; ++itCur)
			{
				// we only serialize item with a string key
				const object& key = itCur.key();
				const object& input = *itCur;
				if (type(key) == LUA_TNUMBER)
				{
					int nKey = object_cast<int>(key);
					const char* sCode = NULL;
					switch (type(input))
					{
					case LUA_TNUMBER:
					{
						double value = object_cast<double>(input);
						char buff[40];
						ParaEngine::StringHelper::fast_dtoa(value, buff, 40, 5); // similar to "%.5f" but without trailing zeros. 
						sCode = buff;
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					case LUA_TBOOLEAN:
					{
						bool bValue = object_cast<bool>(input);
						sCode = bValue ? "true" : "false";
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					case LUA_TSTRING:
					{
						sCode = object_cast<const char*>(input);
						if ((nKey % 2) == 1)
							urlBuilder.InsertParam(nKey / 2, sCode, NULL);
						else
							urlBuilder.InsertParam(nKey / 2 - 1, NULL, sCode);
						break;
					}
					}
				}
				else if (type(key) == LUA_TSTRING)
				{
					const char* sKey = object_cast<const char*>(key);
					const char* sCode = NULL;
					switch (type(input))
					{
					case LUA_TNUMBER:
					{
						double value = object_cast<double>(input);
						char buff[40];
						ParaEngine::StringHelper::fast_dtoa(value, buff, 40, 5); // similar to "%.5f" but without trailing zeros. 
						sCode = buff;
						urlBuilder.AppendParam(sKey, sCode);
						break;
					}
					case LUA_TBOOLEAN:
					{
						bool bValue = object_cast<bool>(input);
						sCode = bValue ? "true" : "false";
						urlBuilder.AppendParam(sKey, sCode);
						break;
					}
					case LUA_TSTRING:
					{
						sCode = object_cast<const char*>(input);
						urlBuilder.AppendParam(sKey, sCode);
						break;
					}
					}
				}
			}
		}
		return urlBuilder.ToString();
	}
#ifdef USE_TINY_JSON
	template <class T>
	void traverse(json::grammar<char>::variant const& var, const object& outTable, const T& sKey, bool bFirstTable = false)
	{
		if (var->empty())
		{
			// variant is empty => it's a "null" value
		}
		else if (var->type() == typeid(bool))
		{
			// variant is of type "bool"...
			bool bValue = boost::any_cast<bool>(*var);
			outTable[sKey] = bValue;
		}
		else if (var->type() == typeid(int))
		{
			// variant is of type "int"...
			int iValue = boost::any_cast<int>(*var);
			outTable[sKey] = iValue;
		}
		else if (var->type() == typeid(double))
		{
			// variant is of type "double"...
			double dValue = boost::any_cast<double>(*var);
			outTable[sKey] = dValue;

		}
		else if (var->type() == typeid(std::string))
		{
			// variant is a string...
			std::string strValue = boost::any_cast<std::string>(*var);
			outTable[sKey] = strValue;
		}
		else if (var->type() == typeid(json::grammar<char>::array))
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an array => use recursion
				json::grammar<char>::array const& a = boost::any_cast<json::grammar<char>::array>(*var);

				int i = 0;
				for (json::grammar<char>::array::const_iterator it = a.begin(); it != a.end(); ++it)
				{
					traverse(*it, table, ++i);
				}
			}
			else
			{
				// variant is an array => use recursion
				json::grammar<char>::array const& a = boost::any_cast<json::grammar<char>::array>(*var);

				int i = 0;
				for (json::grammar<char>::array::const_iterator it = a.begin(); it != a.end(); ++it)
				{
					traverse(*it, outTable, ++i);
				}
			}

		}
		else if (var->type() == typeid(json::grammar<char>::object))
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an object => use recursion
				json::grammar<char>::object const& o = boost::any_cast<json::grammar<char>::object>(*var);

				for (json::grammar<char>::object::const_iterator it = o.begin(); it != o.end(); ++it)
				{
					std::string strName = (*it).first;
					traverse((*it).second, table, strName);
				}
			}
			else
			{
				// variant is an object => use recursion
				json::grammar<char>::object const& o = boost::any_cast<json::grammar<char>::object>(*var);

				for (json::grammar<char>::object::const_iterator it = o.begin(); it != o.end(); ++it)
				{
					std::string strName = (*it).first;
					traverse((*it).second, outTable, strName);
				}
			}
		}
		else
		{
			// ERROR: unknown type...
		}
	}
#elif defined USE_RAPID_JSON
	template <class T>
	void traverse(const rapidjson::Value& var, const object& outTable, const T& sKey, bool bFirstTable = false)
	{
		if (var.IsNull())
		{
			// variant is empty => it's a "null" value
		}
		else if (var.IsBool())
		{
			// variant is of type "bool"...
			outTable[sKey] = var.GetBool();
		}
		//else if(var.isIntegral())
		//{
		//	// variant is of type "int"...
		//	outTable[sKey] = var.asInt();
		//}
		//else if(var.isDouble())
		else if (var.IsNumber())
		{
			// variant is of type "double"...
			outTable[sKey] = var.GetDouble();

		}
		else if (var.IsString())
		{
			// variant is a string...
			outTable[sKey] = var.GetString();
		}
		else if (var.IsArray())
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an array => use recursion
				int nSize = var.Size();
				for (int i = 0; i < nSize; ++i)
				{
					traverse(var[i], table, i + 1); // since NPL use 1 based index
				}
			}
			else
			{
				// variant is an array => use recursion
				int nSize = var.Size();
				for (int i = 0; i < nSize; ++i)
				{
					traverse(var[i], outTable, i + 1); // since NPL use 1 based index
				}
			}

		}
		else if (var.IsObject())
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an object => use recursion
				rapidjson::Value::ConstMemberIterator itEnd = var.MemberonEnd();
				for (rapidjson::Value::ConstMemberIterator it = var.MemberonBegin(); it != itEnd; ++it)
				{
					std::string strName = it->name.GetString();
					traverse(it->value, table, strName);
				}
			}
			else
			{
				// variant is an object => use recursion
				rapidjson::Value::ConstMemberIterator itEnd = var.MemberonEnd();
				for (rapidjson::Value::ConstMemberIterator it = var.MemberonBegin(); it != itEnd; ++it)
				{
					std::string strName = it->name.GetString();
					traverse(it->value, outTable, strName);
				}
			}
		}
		else
		{
			// ERROR: unknown type...
		}
	}
#else
	template <class T>
	void traverse(const Json::Value& var, const object& outTable, const T& sKey, bool bFirstTable = false)
	{
		if (!var)
		{
			// variant is empty => it's a "null" value
		}
		else if (var.isBool())
		{
			// variant is of type "bool"...
			outTable[sKey] = var.asBool();
		}
		//else if(var.isIntegral())
		//{
		//	// variant is of type "int"...
		//	outTable[sKey] = var.asInt();
		//}
		//else if(var.isDouble())
		else if (var.isNumeric())
		{
			// variant is of type "double"...
			outTable[sKey] = var.asDouble();

		}
		else if (var.isString())
		{
			// variant is a string...
			outTable[sKey] = var.asString();
		}
		else if (var.isArray())
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an array => use recursion
				int nSize = var.size();
				for (int i = 0; i < nSize; ++i)
				{
					traverse(var[i], table, i + 1); // since NPL use 1 based index
				}
			}
			else
			{
				// variant is an array => use recursion
				int nSize = var.size();
				for (int i = 0; i < nSize; ++i)
				{
					traverse(var[i], outTable, i + 1); // since NPL use 1 based index
				}
			}

		}
		else if (var.isObject())
		{
			if (!bFirstTable)
			{
				object table = newtable(outTable.interpreter());
				outTable[sKey] = table;

				// variant is an object => use recursion
				Json::Value::const_iterator itEnd = var.end();
				for (Json::Value::const_iterator it = var.begin(); it != itEnd; ++it)
				{
					std::string strName = it.memberName();
					traverse(*it, table, strName);
				}
			}
			else
			{
				// variant is an object => use recursion
				Json::Value::const_iterator itEnd = var.end();
				for (Json::Value::const_iterator it = var.begin(); it != itEnd; ++it)
				{
					std::string strName = it.memberName();
					traverse(*it, outTable, strName);
				}
			}
		}
		else
		{
			// ERROR: unknown type...
		}
	}
#endif
	bool CNPL::FromJson(const char* sJson, const object& output)
	{
		if (sJson == NULL || sJson[0] == '\0' || type(output) != LUA_TTABLE)
			return false;
		try
		{
#ifdef USE_TINY_JSON
			std::string json = sJson;
			json::grammar<char>::variant var = json::parse(json.begin(), json.end());

			if (var->type() != typeid(json::grammar<char>::object))
			{
				// ERROR: parsing failed (bad format)
				return false;
			}

			// further processing of the JSON object model
			traverse(var, output, 0, true);
#elif defined USE_RAPID_JSON
			rapidjson::Document doc;
			doc.Parse<0>(sJson);
			if (doc.HasParseError())
			{
				// report to the user the failure and their locations in the document.
				OUTPUT_LOG("warning: NPL.FromJson cannot parse input string. error message is %s\n", doc.GetParseError());
				return false;
			}
			traverse(doc, output, 0, true);
#else
			Json::Value var;   // will contains the root value after parsing.
			// strict mode: no comments are allowed, root must be array or object, and string must be in utf8
			Json::Reader reader(Json::Features().strictMode());

			bool parsingSuccessful = reader.parse(sJson, sJson + strlen(sJson), var, false);
			if (!parsingSuccessful)
			{
				// report to the user the failure and their locations in the document.
				OUTPUT_LOG("warning: NPL.FromJson cannot parse input string. error message is %s\n", reader.getFormatedErrorMessages().c_str());
				return false;
			}
			traverse(var, output, 0, true);
#endif
		}
		catch (...)
		{
			OUTPUT_LOG("error parsing json string. NPL::FromJson throws an exception. \n");
			return false;
		}
		return true;
	}


	const string& CNPL::ToJson2(const object& input, bool bUseEmptyArray)
	{
		NPL::NPLRuntimeState_ptr runtime_state = NPL::CNPLRuntimeState::GetRuntimeStateFromLuaObject(input);
		if (runtime_state.get() != 0)
		{
			std::string& sCode = runtime_state->GetStringBuffer(0);
			sCode.clear();
			NPL::NPLHelper::SerializeToJson(input, sCode, 0, NULL, bUseEmptyArray);
			return sCode;
		}
		else
		{
			return CGlobals::GetString();
		}
	}

	const string& CNPL::ToJson(const object& output)
	{
		return ToJson2(output, false);
	}

	namespace
	{
		// Only snapshot inputs and publish results on the NPL thread. The
		// same codec implements the synchronous API and detached save work.
		struct NplCodec
		{
			std::string content, result;
			int windowBits = 15, level = Z_DEFAULT_COMPRESSION;
			bool decompress = false;
			const char* error = nullptr;

			bool Read(const object& options, bool decode)
			{
				if (type(options) != LUA_TTABLE) return false;
				decompress = decode;
				std::string method;
				NPL::NPLHelper::LuaObjectToString(options["method"], method);
				NPL::NPLHelper::LuaObjectToString(options["content"], content);
				if (type(options["windowBits"]) == LUA_TNUMBER)
					windowBits = object_cast<int>(options["windowBits"]);
				if (!decompress && type(options["level"]) == LUA_TNUMBER)
					level = object_cast<int>(options["level"]);
				if (!decompress && content.empty()) return false;
				if (method == "gzip")
				{
					// Preserve the original gzip offset and raw zlib modes.
					if (windowBits > INT_MAX - 16 || windowBits < INT_MIN + 16) return false;
					windowBits += windowBits > 0 ? 16 : -16;
				}
				return method == "zlib" || method == "gzip";
			}

			void Run()
			{
				z_stream zs = {};
				const int init = decompress ? inflateInit2(&zs, windowBits) :
					deflateInit2(&zs, level, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY);
				if (init != Z_OK)
				{
					error = decompress ? "NPL::Decompress inflateInit failed while decompressing." :
						"NPL::Compress deflateInit failed while compressing.";
					return;
				}
				struct EndStream
				{
					z_stream* stream;
					bool decode;
					~EndStream() { if (decode) inflateEnd(stream); else deflateEnd(stream); }
				} endStream{ &zs, decompress };

				zs.next_in = reinterpret_cast<Bytef*>(&content[0]);
				zs.avail_in = static_cast<uInt>(content.size());
				char buffer[NPL_ZLIB_CHUNK];
				int ret;
				do
				{
					zs.next_out = reinterpret_cast<Bytef*>(buffer);
					zs.avail_out = sizeof(buffer);
					ret = decompress ? inflate(&zs, Z_NO_FLUSH) : deflate(&zs, Z_FINISH);
					result.append(buffer, sizeof(buffer) - zs.avail_out);
				} while (ret == Z_OK);
				if (ret != Z_STREAM_END)
					error = decompress ? "NPL::Decompress inflateInit an error occurred that was not EOF" :
						"NPL::Compress failed an error occurred that was not EOF.";
			}

			bool Publish(const object& options) const
			{
				if (error)
				{
					OUTPUT_LOG("warning: %s\n", error);
					return false;
				}
				options["result"] = result;
				return true;
			}
		};

#ifdef _WIN32
		struct SaveCodecJob
		{
			NplCodec codec;
			std::atomic<bool> done{false};
			std::thread worker;

			void Run() noexcept
			{
				try { codec.Run(); }
				catch (...) { codec.error = "NPL save codec could not process input."; }
				std::string().swap(codec.content);
				done.store(true);
			}

			~SaveCodecJob() { if (worker.joinable()) worker.join(); }
		};

		thread_local std::unique_ptr<SaveCodecJob> saveCodec;

		// Root the original table across coroutine switches and collections.
		// A registry is shared by one VM's coroutines, not other NPL states.
		// The worker and the thread-local destructor never touch the VM.
		void SetCodecTable(lua_State* L, const object* options)
		{
			lua_pushlightuserdata(L, saveCodec.get());
			if (options) options->push(L);
			else lua_pushnil(L);
			lua_rawset(L, LUA_REGISTRYINDEX);
		}

		bool OwnsCodec(lua_State* L, const object& options, bool discard)
		{
			lua_pushlightuserdata(L, saveCodec.get());
			lua_rawget(L, LUA_REGISTRYINDEX);
			bool match = lua_istable(L, -1) != 0;
			if (match && !discard)
			{
				options.push(L);
				match = lua_rawequal(L, -1, -2) != 0;
				lua_pop(L, 1);
			}
			lua_pop(L, 1);
			return match;
		}
#endif
	}

	bool CNPL::Compress(const object& output)
	{
		NplCodec codec;
		if (!codec.Read(output, false)) return false;
		codec.Run();
		return codec.Publish(output);
	}

	bool CNPL::Decompress(const object& output)
	{
		NplCodec codec;
		if (!codec.Read(output, true)) return false;
		codec.Run();
		return codec.Publish(output);
	}

#ifdef _WIN32
	int CNPL::StartSaveCodec(const object& options, bool decompress)
	{
		if (saveCodec || !options.is_valid() || type(options) != LUA_TTABLE) return 0;
		// Keep metatable lookups and their side effects synchronous.
		auto* L = options.interpreter();
		options.push(L);
		const int hasMetatable = lua_getmetatable(L, -1);
		lua_pop(L, 1 + hasMetatable);
		if (hasMetatable) return 0;
		try
		{
			auto job = std::make_unique<SaveCodecJob>();
			if (!job->codec.Read(options, decompress) || saveCodec) return 0;
			job->worker = std::thread(&SaveCodecJob::Run, job.get());
			saveCodec = std::move(job);
		}
		catch (...) { return 0; }
		SetCodecTable(L, &options);
		return 1;
	}

	int CNPL::PollSaveCodec(const object& options, bool wait)
	{
		if (!saveCodec || !options.is_valid()) return -1;
		auto* L = options.interpreter();
		const bool discard = wait && type(options) == LUA_TNIL;
		if (!OwnsCodec(L, options, discard)) return -1;
		if (!wait && !saveCodec->done.load()) return 0;
		SetCodecTable(L, nullptr);
		auto job = std::move(saveCodec);
		job->worker.join();
		return !discard && job->codec.Publish(options) ? 1 : -1;
	}
#endif

	luabind::object CNPL::GetLuaState(const string& name, const object& output)
	{
		auto pRuntimeState = NPL::CNPLRuntime::GetInstance()->GetRuntimeState(name);
		if (pRuntimeState)
		{
			lua_State* L = pRuntimeState->GetLuaState();
			LUA_INTEGER v = (LUA_INTEGER)L;
			output["value_str"] = std::to_string(v);
			/*output["value"] = v;

			output["high"] = (LUA_INTEGER)(((uint64_t)L & 0xFFFFFFFF00000000LL) >> 32);
			output["low"] = (LUA_INTEGER)((uint64_t)L & 0xFFFFFFFFLL);*/

		}
		return output;
	}

	luabind::object CNPL::LoadTableFromString(const object& input)
	{
		if (type(input) == LUA_TSTRING)
		{
			luabind::object out;
			int nSize = 0;
			const char* pStr = NPL::NPLHelper::LuaObjectToString(input, &nSize);
			NPL::NPLHelper::StringToLuaObject(pStr, nSize, out, input.interpreter());
			return out;
		}
		return luabind::object();
	}

	luabind::object CNPL::LoadObjectFromString(const object& input)
	{
		if (type(input) == LUA_TSTRING)
		{
			luabind::object out;
			int nSize = 0;
			const char* pStr = NPL::NPLHelper::LuaObjectToString(input, &nSize);
			NPL::NPLHelper::StringToAnyObject(pStr, nSize, out, input.interpreter());
			return out;
		}
		return luabind::object();
	}

	ParaScripting::ParaNPLRuntimeState CNPL::CreateRuntimeState(const string& name, int type_)
	{
		return ParaScripting::ParaNPLRuntimeState(NPL::CNPLRuntime::GetInstance()->CreateRuntimeState(name, (NPL::NPLRuntimeStateType)type_));
	}

	ParaScripting::ParaNPLRuntimeState CNPL::GetRuntimeState(const string& name)
	{
		return ParaScripting::ParaNPLRuntimeState(NPL::CNPLRuntime::GetInstance()->GetRuntimeState(name));
	}

	ParaScripting::ParaNPLRuntimeState CNPL::CreateGetRuntimeState(const string& name, int type_)
	{
		return ParaScripting::ParaNPLRuntimeState(NPL::CNPLRuntime::GetInstance()->CreateGetRuntimeState(name, (NPL::NPLRuntimeStateType)type_));
	}

	bool CNPL::DeleteRuntimeState(ParaNPLRuntimeState runtime_state)
	{
		if (runtime_state.m_rts != 0)
			return NPL::CNPLRuntime::GetInstance()->DeleteRuntimeState(runtime_state.m_rts->shared_from_this());
		return true;
	}

	void CNPL::StartNetServer(const object& server, const object& port)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_StartNetServer(NPL::NPLHelper::LuaObjectToString(server), NPL::NPLHelper::LuaObjectToString(port));
	}

	void CNPL::StartNetUDPServer(const object& server, const object& port)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_StartNetUDPServer(NPL::NPLHelper::LuaObjectToString(server), object_cast<unsigned short>(port));
	}

	void CNPL::StopNetServer()
	{
		NPL::CNPLRuntime::GetInstance()->NPL_StopNetServer();
	}

	int CNPL::Ping(const char* host, const char* port, unsigned int waitTime, bool bTcp)
	{
		return NPL::CNPLRuntime::NPL_Ping(host, port, waitTime, bTcp);
	}

	void CNPL::StopNetUDPServer()
	{
		NPL::CNPLRuntime::GetInstance()->NPL_StopNetUDPServer();
	}

	void CNPL::AddPublicFile(const string& filename, int nID)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_AddPublicFile(filename, nID);
	}

	void CNPL::ClearPublicFiles()
	{
		NPL::CNPLRuntime::GetInstance()->NPL_ClearPublicFiles();
	}

	bool CNPL::AddNPLRuntimeAddress(const object& npl_address)
	{
		int nType = type(npl_address);
		if (nType == LUA_TTABLE)
		{
			const char* host = 0;
			if (type(npl_address["host"]) == LUA_TSTRING) {
				host = object_cast<const char*>(npl_address["host"]);
			}
			const char* port = 0;
			if (type(npl_address["port"]) == LUA_TSTRING) {
				port = object_cast<const char*>(npl_address["port"]);
			}
			const char* nid = 0;
			if (type(npl_address["nid"]) == LUA_TSTRING) {
				nid = object_cast<const char*>(npl_address["nid"]);
			}

			bool isUDP = false;
			if (type(npl_address["isUDP"]) == LUA_TBOOLEAN) {
				isUDP = object_cast<bool>(npl_address["isUDP"]);
			}

			if (host == 0)
				host = "127.0.0.1";
			if (port == 0)
				port = "60001";
			if (nid == 0)
				nid = "localhost";

			if (isUDP)
			{
				NPL::NPLUDPAddress_ptr address(new NPL::NPLUDPAddress(host, atoi(port), nid));
				return NPL::CNPLRuntime::GetInstance()->GetNetUDPServer()->GetDispatcher().AddNPLUDPAddress(address);
			}
			else
			{
				NPL::NPLRuntimeAddress_ptr address(new NPL::NPLRuntimeAddress(host, port, nid));
				return NPL::CNPLRuntime::GetInstance()->GetNetServer()->GetDispatcher().AddNPLRuntimeAddress(address);
			}

		}
		return false;
	}

	void CNPL::SetUseCompression(bool bCompressIncoming, bool bCompressOutgoing)
	{
		NPL::CNPLRuntime::GetInstance()->SetUseCompression(bCompressIncoming, bCompressOutgoing);
	}

	void CNPL::SetCompressionKey(const object& input)
	{
		// input: a table, such as { key = "", size = 100, UsePlainTextEncoding = 1}
		int nType = type(input);
		if (nType == LUA_TTABLE)
		{
			const char* sKey = object_cast<const char*>(input["key"]);
			int nSize = 0;
			if (type(input["size"]) == LUA_TNUMBER)
			{
				nSize = object_cast<int>(input["size"]);
			}
			int nUsePlainTextEncoding = 0;
			if (type(input["UsePlainTextEncoding"]) == LUA_TNUMBER)
			{
				nUsePlainTextEncoding = object_cast<int>(input["UsePlainTextEncoding"]);
			}
			NPL::CNPLRuntime::GetInstance()->SetCompressionKey((const byte*)sKey, nSize, nUsePlainTextEncoding);
		}
	}

	string CNPL::GetIP(const char* nid)
	{
		return NPL::CNPLRuntime::GetInstance()->NPL_GetIP(nid);
	}

	void CNPL::accept(const object& tid, const object& nid)
	{
		const char* sTID = NPL::NPLHelper::LuaObjectToString(tid);
		const char* sNID = NPL::NPLHelper::LuaObjectToString(nid);
		NPL::CNPLRuntime::GetInstance()->NPL_accept(sTID, sNID);
	}
	void CNPL::accept_(const char* tid, const char* nid)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_accept(tid, nid);
	}

	void CNPL::SetProtocol(const char* nid, int protocolType)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_SetProtocol(nid, protocolType);

	}

	void CNPL::reject(const object& nid)
	{
		const char* sNID = NULL;
		int nReason = 0;
		if (type(nid) == LUA_TTABLE)
		{
			sNID = NPL::NPLHelper::LuaObjectToString(nid["nid"]);
			if (type(nid["reason"]) == LUA_TNUMBER)
			{
				nReason = object_cast<int>(nid["reason"]);
			}
		}
		else
		{
			sNID = NPL::NPLHelper::LuaObjectToString(nid);
		}
		NPL::CNPLRuntime::GetInstance()->NPL_reject(sNID, nReason);
	}

	void CNPL::reject_(const char* sNID, int nReason)
	{
		NPL::CNPLRuntime::GetInstance()->NPL_reject(sNID, nReason);
	}

	void CNPL::RegisterEvent(int nType, const char* sID, const char* sScript)
	{
		std::string strID = "_n";
		if (nType == 0)
		{
			strID = "_n";
			strID += sID;
			CGlobals::GetEventsCenter()->RegisterEvent(strID, sScript);
		}
	}

	void CNPL::UnregisterEvent(int nType, const char* sID)
	{
		std::string strID = "_n";
		if (nType == 0)
		{
			strID = "_n";
			strID += sID;
			CGlobals::GetEventsCenter()->UnregisterEvent(strID);
		}
	}

	luabind::object CNPL::GetStats(const object& input)
	{
		ParaNPLRuntimeState main_state(CGlobals::GetNPLRuntime()->GetMainRuntimeState());
		return main_state.GetStats(input);
	}

#pragma region NPL Runtime State
	//////////////////////////////////////////////////////////////////////////
	//
	// ParaNPLRuntimeState
	//
	//////////////////////////////////////////////////////////////////////////
	ParaNPLRuntimeState::~ParaNPLRuntimeState()
	{
		//m_rts.reset();
	}

	int ParaNPLRuntimeState::Start()
	{
		if (m_rts != 0)
		{
			m_rts->Run_Async();
		}
		return 0;
	}

	bool ParaNPLRuntimeState::Stop()
	{
		return true;
	}

	luabind::object ParaNPLRuntimeState::GetStats(const object& input)
	{
		int nType = type(input);
		luabind::object output = luabind::newtable(input.interpreter());

		if (nType == LUA_TTABLE)
		{
			for (luabind::iterator itCur(input), itEnd; itCur != itEnd; ++itCur)
			{
				// we only serialize item with a string key
				const object& key = itCur.key();
				if (type(key) == LUA_TSTRING)
				{
					std::string sFieldName = object_cast<const char*>(key);
					if (sFieldName == "connection_count")
					{
						int nConnCount = CGlobals::GetNPLRuntime()->GetNetServer()->GetConnectionManager().get_connection_count();
						output[sFieldName] = nConnCount;
					}
					else if (sFieldName == "nids_str")
					{
						NPL_GetNidsStr_Iterator iter;
						int nConnCount = CGlobals::GetNPLRuntime()->GetNetServer()->GetConnectionManager().ForEachConnection(&iter);
						output[sFieldName] = iter.ToString();
					}
					else if (sFieldName == "nids")
					{
						luabind::object nids_array = luabind::newtable(input.interpreter());
						NPL_GetNidsArray_Iterator iter(nids_array);
						int nConnCount = CGlobals::GetNPLRuntime()->GetNetServer()->GetConnectionManager().ForEachConnection(&iter);
						output[sFieldName] = iter.GetNidArray();
					}
					else if (sFieldName == "loadedfiles")
					{
						luabind::object files_map = luabind::newtable(input.interpreter());
						for (auto item : m_rts->GetLoadedFiles())
						{
							files_map[item.first] = item.second;
						}
						output[sFieldName] = files_map;
					}
				}
			}

		}
		return output;
	}

	ParaNPLRuntimeState::ParaNPLRuntimeState()
	{

	}

	ParaNPLRuntimeState::ParaNPLRuntimeState(NPL::CNPLRuntimeState* rts_)
		: m_rts(rts_)
	{

	}

	ParaNPLRuntimeState::ParaNPLRuntimeState(NPL::NPLRuntimeState_ptr rts_)
		: m_rts(rts_.get())
	{
	}

	bool ParaNPLRuntimeState::IsValid()
	{
		return (m_rts != 0);
	}

	const char* ParaNPLRuntimeState::GetName() const
	{
		if (m_rts != 0)
		{
			return m_rts->GetName().c_str();
		}
		return NULL;
	}

	luabind::object ParaNPLRuntimeState::GetField(const char* sFieldname, const object& output)
	{
		ParaAttributeObject att(m_rts);
		return att.GetField(sFieldname, output);
	}

	void ParaNPLRuntimeState::SetField(const char* sFieldname, const object& input)
	{
		ParaAttributeObject att(m_rts);
		att.SetField(sFieldname, input);
	}

	void ParaNPLRuntimeState::Reset()
	{
		if (m_rts != 0)
		{
			return m_rts->Reset();
		}
	}
	void ParaNPLRuntimeState::Reset1(const char* onResetScode)
	{
		if (m_rts != 0)
		{
			return m_rts->Reset(onResetScode);
		}
	}

	int ParaNPLRuntimeState::GetCurrentQueueSize()
	{
		if (m_rts != 0)
		{
			return m_rts->GetCurrentQueueSize();
		}
		return 0;
	}

	int ParaNPLRuntimeState::GetProcessedMsgCount()
	{
		if (m_rts != 0)
		{
			return m_rts->GetProcessedMsgCount();
		}
		return 0;
	}

	int ParaNPLRuntimeState::GetMsgQueueSize()
	{
		if (m_rts != 0)
		{
			return m_rts->GetMsgQueueSize();
		}
		return 0;
	}

	void ParaNPLRuntimeState::SetMsgQueueSize(int nSize /*= 500*/)
	{
		if (m_rts != 0)
		{
			m_rts->SetMsgQueueSize(nSize);
		}
	}

	void ParaNPLRuntimeState::WaitForMessage()
	{
		if (m_rts != 0)
		{
			m_rts->WaitForMessage();
		}
	}

	void ParaNPLRuntimeState::WaitForMessage2(int nMessageCount)
	{
		if (m_rts != 0)
		{
			m_rts->WaitForMessage(nMessageCount);
		}
	}

	luabind::object ParaNPLRuntimeState::PeekMessage(int nIndex, const object& inout)
	{
		if (m_rts != 0)
		{
			if (type(inout) == LUA_TTABLE)
			{
				NPL::NPLMessage_ptr msg = m_rts->PeekMessage(nIndex);
				if (!msg)
				{
					inout["filename"] = false;
				}
				else
				{
					bool bFilename = false;
					bool bCode = false;
					bool bMsg = false;
					for (luabind::iterator itCur(inout), itEnd; itCur != itEnd; ++itCur)
					{
						// we only serialize item with a string key
						const object& key = itCur.key();
						if (type(key) == LUA_TSTRING)
						{
							std::string sFieldName = object_cast<const char*>(key);
							if (sFieldName == "filename")
							{
								bFilename = true;
							}
							else if (sFieldName == "code")
							{
								bCode = true;
							}
							else if (sFieldName == "msg")
							{
								bMsg = true;
							}
						}
					}
					if (bFilename)
						inout["filename"] = msg->m_filename;
					if (bCode)
						inout["code"] = msg->m_code;
					if (bMsg)
					{
						if (msg->m_code.size() > 4 && strncmp(msg->m_code.c_str(), "msg=", 4) == 0)
						{
							object msgTable = newtable(inout.interpreter());
							NPL::NPLHelper::StringToLuaObject(msg->m_code.c_str() + 4, msg->m_code.size() - 4, msgTable);
							inout["msg"] = msgTable;
						}
					}
				}
			}
		}
		return object(inout);
	}

	luabind::object ParaNPLRuntimeState::PopMessageAt(int nIndex, const object& inout)
	{
		if (m_rts != 0)
		{
			if (type(inout) == LUA_TTABLE)
			{
				NPL::NPLMessage_ptr msg = m_rts->PopMessageAt(nIndex);
				if (!msg)
				{
					inout["filename"] = false;
				}
				else
				{
					bool bProcessMessage = false;
					bool bFilename = false;
					bool bCode = false;
					bool bMsg = false;
					for (luabind::iterator itCur(inout), itEnd; itCur != itEnd; ++itCur)
					{
						// we only serialize item with a string key
						const object& key = itCur.key();
						if (type(key) == LUA_TSTRING)
						{
							std::string sFieldName = object_cast<const char*>(key);
							if (sFieldName == "filename")
							{
								bFilename = true;
							}
							else if (sFieldName == "code")
							{
								bCode = true;
							}
							else if (sFieldName == "msg")
							{
								bMsg = true;
							}
							else if (sFieldName == "process")
							{
								bProcessMessage = true;
							}
						}
					}
					if (bFilename)
						inout["filename"] = msg->m_filename;
					if (bCode)
						inout["code"] = msg->m_code;
					if (bMsg)
					{
						if (msg->m_code.size() > 4 && strncmp(msg->m_code.c_str(), "msg=", 4) == 0)
						{
							object msgTable = newtable(inout.interpreter());
							NPL::NPLHelper::StringToLuaObject(msg->m_code.c_str() + 4, msg->m_code.size() - 4, msgTable);
							inout["msg"] = msgTable;
						}
					}
					if (bProcessMessage)
					{
						inout["result"] = m_rts->ProcessMsg(msg);
					}
				}
			}
		}
		return object(inout);
	}

#pragma endregion NPL Runtime State
}// namespace ParaScripting
