//-----------------------------------------------------------------------------
// Class:	Url loaders
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2009.9.1
// Desc: 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "NPLHelper.h"
#include "AISimulator.h"
#include "NPLRuntime.h"
#include "UrlLoaders.h"
#include "AsyncLoader.h"
#include <climits>
#include <new>
#ifndef __EMSCRIPTEN__
#include "HttpDownload.h"
#if defined(PLATFORM_WINDOWS) && !defined(PARAENGINE_SERVER)
#include "WindowsAssetCdn.h"
#include "AssetCdnDns.h"
#endif
#endif

#ifdef __EMSCRIPTEN__
#include <cctype>
#include <emscripten.h>
#include <emscripten/fetch.h>
#include <emscripten/val.h>
#include <emscripten/html5.h>
#include <emscripten/bind.h>
#endif
#ifdef PARAENGINE_CLIENT
#include "memdebug.h"
#endif

using namespace ParaEngine;


ParaEngine::upload_context::upload_context(const char* data, int nDataSize /*= 0*/)
	:m_pData(data), m_nBytesSent(0), m_nDataSize(nDataSize)
{
	if (m_nDataSize == 0 && m_pData)
	{
		m_nDataSize = strlen(m_pData);
	}
}

AbortController::AbortController(const char* name) : m_aborted(false), m_sRequestName(name)
{
	if (!m_sRequestName.empty()) {
		CAsyncLoader::GetSingleton().AddAbortableRequest(m_sRequestName.c_str());
	}

}

AbortController::~AbortController()
{
	if (!m_sRequestName.empty()) {
		CAsyncLoader::GetSingleton().RemoveAbortableRequest(m_sRequestName.c_str());
	}
}

bool AbortController::isAborted() const {
	return m_aborted.load() || (!m_sRequestName.empty() && CAsyncLoader::GetSingleton().IsRequestAborted(m_sRequestName.c_str()));
}

//////////////////////////////////////////////////////////////////////////
//
// CUrlLoader
//
//////////////////////////////////////////////////////////////////////////
ParaEngine::CUrlLoader::CUrlLoader(const string& url)
	: m_url(url), m_nEstimatedSizeInBytes(0)
{
}
ParaEngine::CUrlLoader::CUrlLoader()
	: m_nEstimatedSizeInBytes(0)
{
}

ParaEngine::CUrlLoader::~CUrlLoader()
{

}

const char* ParaEngine::CUrlLoader::GetFileName()
{
	return m_url.c_str();
}

void ParaEngine::CUrlLoader::SetUrl(const char* url)
{
	if (url)
		m_url = url;
}

HRESULT ParaEngine::CUrlLoader::Decompress(void** ppData, int* pcBytes)
{
	return S_OK;
}

void ParaEngine::CUrlLoader::CleanUp()
{
}

HRESULT ParaEngine::CUrlLoader::Destroy()
{
	return S_OK;
}

HRESULT ParaEngine::CUrlLoader::Load()
{
	return S_OK;
}

void ParaEngine::CUrlLoader::SetEstimatedSizeInBytes(int nSize)
{
	m_nEstimatedSizeInBytes = nSize;
}

int ParaEngine::CUrlLoader::GetEstimatedSizeInBytes()
{
	return m_nEstimatedSizeInBytes;
}

//////////////////////////////////////////////////////////////////////////
//
// CUrlProcessor
//
//////////////////////////////////////////////////////////////////////////
// Existing desktop callbacks use the same script for progress and completion.
// Buffered web downloads historically dispatched only the final callback.
#ifdef __EMSCRIPTEN__
static constexpr bool legacyDownloadProgress = false;
#else
static constexpr bool legacyDownloadProgress = true;
#endif

ParaEngine::CUrlProcessor::CUrlProcessor()
	:m_nTimeOutTime(DEFAULT_TIME_OUT), m_nStartTime(0), m_responseCode(0), m_nLastProgressTime(0),
	m_pUserData(0), m_returnCode(CURLE_OK), m_type(URL_REQUEST_HTTP_AUTO),
	m_nPriority(0), m_nStatus(URL_REQUEST_UNSTARTED), m_pfuncCallBack(0), m_nBytesReceived(0), m_pUploadContext(NULL),
	m_nTotalBytes(0), m_nUserDataType(0), m_pFile(NULL), m_pThreadLocalData(NULL), m_bForbidReuse(false), m_bEnableProgressUpdate(legacyDownloadProgress), m_bIsSyncCallbackMode(false),
	m_needResumeDownload(false), m_lastDownloadSize(0), m_bEnableDataStreaming(false)
{
#ifndef __EMSCRIPTEN__
	m_pHttpHeaders = 0;
	m_pFormPost = 0;
	m_pFormLast = 0;
#endif
}

ParaEngine::CUrlProcessor::CUrlProcessor(const string& url, const string& npl_callback)
	:m_nTimeOutTime(DEFAULT_TIME_OUT), m_nStartTime(0), m_responseCode(0), m_nLastProgressTime(0),
	m_pUserData(0), m_returnCode(CURLE_OK), m_type(URL_REQUEST_HTTP_AUTO),
	m_nPriority(0), m_nStatus(URL_REQUEST_UNSTARTED), m_pfuncCallBack(0), m_nBytesReceived(0), m_pUploadContext(NULL),
	m_nTotalBytes(0), m_nUserDataType(0), m_pFile(NULL), m_pThreadLocalData(NULL), m_bForbidReuse(false), m_bEnableProgressUpdate(legacyDownloadProgress), m_bIsSyncCallbackMode(false),
	m_needResumeDownload(false), m_lastDownloadSize(0), m_bEnableDataStreaming(false)
{
#ifndef __EMSCRIPTEN__
	m_pHttpHeaders = 0;
	m_pFormPost = 0;
	m_pFormLast = 0;
#endif
	m_url = url;
	SetScriptCallback(npl_callback.c_str());
}


ParaEngine::CUrlProcessor::~CUrlProcessor()
{
	CleanUp();
	if (m_abortController)
		m_abortController->abort();
}

void ParaEngine::CUrlProcessor::CleanUp()
{
	SAFE_DELETE(m_pFile);
#ifndef __EMSCRIPTEN__
	if (m_pFormPost)
	{
		/* then cleanup the form post chain */
		curl_formfree(m_pFormPost);
		m_pFormPost = NULL;
	}
	if (m_pHttpHeaders)
	{
		curl_slist_free_all(m_pHttpHeaders);
		m_pHttpHeaders = NULL;
	}
#endif
	SafeDeleteUserData();
	SAFE_DELETE(m_pUploadContext);
}

void ParaEngine::CUrlProcessor::SafeDeleteUserData()
{
	if (m_nUserDataType > 0)
	{
		if (m_nUserDataType == 1)
		{
			SAFE_DELETE(m_pUserData);
		}
	}
}

void CUrlProcessor::SetProcessorWorkerData(IProcessorWorkerData * pThreadLocalData)
{
	m_pThreadLocalData = pThreadLocalData;
}

ParaEngine::IProcessorWorkerData * CUrlProcessor::GetProcessorWorkerData()
{
	return m_pThreadLocalData;
}

HRESULT ParaEngine::CUrlProcessor::LockDeviceObject()
{
	return S_OK;
}

HRESULT ParaEngine::CUrlProcessor::UnLockDeviceObject()
{
	// complete the task
	CompleteTask();
	return S_OK;
}

HRESULT ParaEngine::CUrlProcessor::Destroy()
{
	return S_OK;
}

#ifdef __EMSCRIPTEN__
static bool isForbiddenBrowserRequestHeader(const std::string& headerName)
{
	std::string lower;
	lower.reserve(headerName.size());
	for (unsigned char ch : headerName)
	{
		lower.push_back(static_cast<char>(std::tolower(ch)));
	}
	if (lower.rfind("proxy-", 0) == 0 || lower.rfind("sec-", 0) == 0)
		return true;
	return lower == "origin"
		|| lower == "host"
		|| lower == "referer"
		|| lower == "user-agent"
		|| lower == "content-length"
		|| lower == "connection"
		|| lower == "accept-encoding"
		|| lower == "accept-charset"
		|| lower == "cookie"
		|| lower == "cookie2"
		|| lower == "date"
		|| lower == "dnt"
		|| lower == "expect"
		|| lower == "keep-alive"
		|| lower == "te"
		|| lower == "trailer"
		|| lower == "transfer-encoding"
		|| lower == "upgrade"
		|| lower == "via";
}

static std::vector<const char*> buildSafeEmscriptenFetchHeaders(const std::vector<std::string>& rawHeaders)
{
	std::vector<const char*> out;
	out.reserve(rawHeaders.size() + 1);
	for (size_t i = 0; i + 1 < rawHeaders.size(); i += 2)
	{
		if (isForbiddenBrowserRequestHeader(rawHeaders[i]))
			continue;
		out.push_back(rawHeaders[i].c_str());
		out.push_back(rawHeaders[i + 1].c_str());
	}
	out.push_back(0);
	return out;
}

static std::string GetFetchMethod(NPL::NPLObjectProxy* options, const std::string& body)
{
	if (options)
	{
		auto method = options->GetField("CURLOPT_CUSTOMREQUEST");
		if (method.GetType() == NPL::NPLObjectBase::NPLObjectType_String)
			return method.c_str();
	}
	return body.empty() ? "GET" : "POST";
}

static emscripten::val JSFetch(ParaEngine::CUrlProcessor* self, std::function<void()> callback) {
	emscripten::val fetch = emscripten::val::global("jsfetch");
	emscripten::val options = emscripten::val::object();
	emscripten::val headers = emscripten::val::object();
	for (size_t i = 0; i + 1 < self->m_request_headers.size(); i += 2)
	{
		auto& key = self->m_request_headers[i];
		auto& value = self->m_request_headers[i + 1];
		if (isForbiddenBrowserRequestHeader(key))
			continue;
		headers.set(emscripten::val(key), emscripten::val(value));
	}
	options.set(emscripten::val("headers"), headers);

	const auto method = GetFetchMethod(self->m_options.get(), self->m_sRequestData);
	options.set(emscripten::val("method"), emscripten::val(method));
	if (method != "GET" && method != "HEAD" && !self->m_sRequestData.empty())
	{
		options.set(emscripten::val("body"), emscripten::val(self->m_sRequestData));
	}

	emscripten::val response = co_await fetch(emscripten::val(self->m_url), options);
	self->m_responseCode = response["status"].as<int>();

	if (!response["headers"].isUndefined() && !response["headers"].isNull())
	{
		self->m_fetch_response_header = response["headers"].as<std::string>();
		if (!self->m_fetch_response_header.empty())
		{
			self->write_header_callback(self->m_fetch_response_header.data(), self->m_fetch_response_header.size(), 1);
		}
	}

	bool is_stream = !response["stream"].isUndefined() && response["stream"].as<bool>();
	emscripten::val response_body = response["body"];
	if (is_stream)
	{
		while (true)
		{
			emscripten::val response_body_value = co_await response_body();
			if (response_body_value["done"].as<bool>()) break;
			self->m_fetch_response_data = response_body_value["value"].as<std::string>();
			int nSize = (int)self->m_fetch_response_data.size();
			auto nDataRead = self->write_data_callback(self->m_fetch_response_data.data(), nSize, 1);
			if ((int)nDataRead < nSize) {
				response["abort"]();
				break;
			}
		}
	}
	else if (!response_body.isUndefined() && !response_body.isNull() && response_body.isString())
	{
		self->m_fetch_response_data = response_body.as<std::string>();
		if (!self->m_fetch_response_data.empty())
		{
			self->write_data_callback(self->m_fetch_response_data.data(), self->m_fetch_response_data.size(), 1);
		}
	}

	self->m_fetch_response_data.clear();
	self->m_bAsyncCompleted = true;
	self->m_nStatus = ParaEngine::CUrlProcessor::URL_REQUEST_COMPLETED;
	callback();
}

bool ParaEngine::CUrlProcessor::AsyncProcess(std::function<void()> callback)
{
	m_bAsyncCompleted = false;
	m_fetch_response_header.clear();
	m_fetch_response_data.clear();

	if (IsEnableDataStreaming()) {
		JSFetch(this, callback);
		return true;
	}
	std::vector<const char*> request_headers = buildSafeEmscriptenFetchHeaders(m_request_headers);

	m_async_callback = callback;
	auto fetch_finished_callback = [](emscripten_fetch_t *fetch) {
		auto self = (ParaEngine::CUrlProcessor*)(fetch->userData);
		if (!self || self->m_async_callback == nullptr) {
			emscripten_fetch_close(fetch);
			return;
		}
		self->m_responseCode = fetch->status;
		size_t headersLengthBytes = emscripten_fetch_get_response_headers_length(fetch);
		if (headersLengthBytes > 0)
		{
			std::vector<char> headerBuf(headersLengthBytes + 1, 0);
			size_t written = emscripten_fetch_get_response_headers(fetch, headerBuf.data(), headersLengthBytes + 1);
			self->m_fetch_response_header.assign(headerBuf.data(), written <= headersLengthBytes ? written : strlen(headerBuf.data()));
		}
		if (fetch->totalBytes > 0 && fetch->data != nullptr)
		{
			self->m_fetch_response_data.resize((size_t)fetch->totalBytes);
			memcpy((void*)(self->m_fetch_response_data.data()), fetch->data, (size_t)fetch->totalBytes);
		}

		if (self->IsEnableDataStreaming() && !self->m_fetch_response_data.empty()) {
			self->write_data_callback((void*)self->m_fetch_response_data.data(), self->m_fetch_response_data.size(), 1);
		}

		self->m_bAsyncCompleted = true;
		self->m_nStatus = CUrlProcessor::URL_REQUEST_COMPLETED;
		auto cb = std::move(self->m_async_callback);
		self->m_async_callback = nullptr;
		emscripten_fetch_close(fetch);
		if (cb) cb();
	};
	
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
	const auto method = GetFetchMethod(m_options.get(), m_sRequestData);
    strncpy(attr.requestMethod, method.c_str(), sizeof(attr.requestMethod) - 1);
	attr.requestMethod[sizeof(attr.requestMethod) - 1] = '\0';
    attr.userData = this;
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
	if (method != "GET" && method != "HEAD" && !m_sRequestData.empty())
	{
		attr.requestData = m_sRequestData.c_str();
		attr.requestDataSize = m_sRequestData.size();
	}
	attr.requestHeaders = request_headers.data();
	attr.onsuccess = fetch_finished_callback;
	attr.onerror = fetch_finished_callback;
	if (IsEnableProgressUpdate() && !m_sSaveToFileName.empty() && !m_sNPLCallback.empty()) {
		attr.onprogress = [](emscripten_fetch_t *fetch) {
			auto self = static_cast<CUrlProcessor*>(fetch->userData);
			// Buffered fetches report cumulative bytes in dataOffset during progress.
			self->progress_callback(fetch->totalBytes, fetch->dataOffset, 0, 0);
		};
	}

	if (!emscripten_fetch(&attr, m_url.c_str()))
	{
		// A fetch that could not start has no completion event. Report the
		// transport failure so the caller can retry or release its waiters.
		m_responseCode = 0;
		m_bAsyncCompleted = true;
		m_nStatus = URL_REQUEST_COMPLETED;
		auto cb = std::move(m_async_callback);
		if (cb) cb();
	}
	return true;
}
#endif

void ParaEngine::CUrlProcessor::EmscriptenFetch()
{
#ifdef __EMSCRIPTEN__
	std::vector<const char*> request_headers = buildSafeEmscriptenFetchHeaders(m_request_headers);

    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
	const auto method = GetFetchMethod(m_options.get(), m_sRequestData);
    strcpy(attr.requestMethod, method.c_str());
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_SYNCHRONOUS;
	attr.requestData = m_sRequestData.c_str();
	attr.requestDataSize = m_sRequestData.size();
	attr.requestHeaders = request_headers.data();
	emscripten_fetch_t *fetch = emscripten_fetch(&attr, m_url.c_str()); // Blocks here until the operation is complete.
	m_responseCode = fetch->status;
	std::vector<char> response_header;
	size_t headersLengthBytes = emscripten_fetch_get_response_headers_length(fetch) + 1;
	response_header.resize(headersLengthBytes);
  	emscripten_fetch_get_response_headers(fetch, response_header.data(), headersLengthBytes);
	write_header_callback(response_header.data(), response_header.size(), 1);
	write_data_callback((void*)(fetch->data), fetch->totalBytes, 1);
  	emscripten_fetch_close(fetch); // Also free data on failure.
	m_nStatus = CUrlProcessor::URL_REQUEST_COMPLETED;
	// if (m_responseCode != 200)
	// {
	// 	std::cout << "=================request error=================" << std::endl;
	// 	std::cout << "method: " << method << std::endl;
	// 	std::cout << "url: " << m_url << std::endl;
	// 	std::cout << "request data:" << m_sRequestData << std::endl;
	// 	std::cout << "status code: " << m_responseCode << std::endl;
	// 	std::cout << "response header size: " << headersLengthBytes << std::endl;
	// 	std::cout << "response data size: " << fetch->totalBytes << std::endl;
	// 	std::cout << "thread id: " << std::this_thread::get_id() << std::endl;
	// 	// std::cout << "response header:" << response_header << std::endl;
	// }
#endif
	// return S_OK;
}

void ParaEngine::CUrlProcessor::EmscriptenFetch2()
{
#ifdef __EMSCRIPTEN__
    m_fetch_finish = false;
	if (IsEnableDataStreaming()) {
		JSFetch(this, [this](){
			this->m_fetch_finish = true;
		});
		while (!m_fetch_finish) emscripten_sleep(100);
		return;
	}
	std::vector<const char*> request_headers = buildSafeEmscriptenFetchHeaders(m_request_headers);

    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
	const auto method = GetFetchMethod(m_options.get(), m_sRequestData);
    strncpy(attr.requestMethod, method.c_str(), sizeof(attr.requestMethod) - 1);
	attr.requestMethod[sizeof(attr.requestMethod) - 1] = '\0';
    attr.userData = this;
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
	if (method != "GET" && method != "HEAD" && !m_sRequestData.empty())
	{
		attr.requestData = m_sRequestData.c_str();
		attr.requestDataSize = m_sRequestData.size();
	}
	attr.requestHeaders = request_headers.data();
	attr.onsuccess = [](emscripten_fetch_t *fetch) { 
		auto self = (ParaEngine::CUrlProcessor*)fetch->userData;
		self->m_fetch_finish = true; 
	};
	attr.onerror = [](emscripten_fetch_t *fetch) { 
		auto self = (ParaEngine::CUrlProcessor*)fetch->userData;
		self->m_fetch_finish = true; 
	};
	emscripten_fetch_t *fetch = emscripten_fetch(&attr, m_url.c_str());
	while (!m_fetch_finish) emscripten_sleep(100);
	m_responseCode = fetch->status;
	size_t headersLengthBytes = emscripten_fetch_get_response_headers_length(fetch);
	if (headersLengthBytes > 0)
	{
		std::vector<char> response_header(headersLengthBytes + 1, 0);
		size_t written = emscripten_fetch_get_response_headers(fetch, response_header.data(), headersLengthBytes + 1);
		size_t actualLen = written <= headersLengthBytes ? written : strlen(response_header.data());
		if (actualLen > 0) write_header_callback(response_header.data(), actualLen, 1);
	}
	if (fetch->totalBytes > 0 && fetch->data != nullptr)
	{
		write_data_callback((void*)(fetch->data), (size_t)fetch->totalBytes, 1);
	}
  	emscripten_fetch_close(fetch);
	m_nStatus = CUrlProcessor::URL_REQUEST_COMPLETED;
#endif
}


HRESULT ParaEngine::CUrlProcessor::Process(void* pData, int cBytes)
{
#ifdef __EMSCRIPTEN__
	if (!m_bAsyncCompleted && m_responseCode == 0) 
	{
#ifdef EMSCRIPTEN_SINGLE_THREAD
		EmscriptenFetch2();
#else
		EmscriptenFetch();
#endif 
	}
	else if (m_bAsyncCompleted)
	{
		if (!IsEnableDataStreaming()) {
			if (!m_fetch_response_header.empty()) {
				write_header_callback((void*)m_fetch_response_header.data(), m_fetch_response_header.size(), 1);
			}
			if (!m_fetch_response_data.empty()) {
				write_data_callback((void*)m_fetch_response_data.data(), m_fetch_response_data.size(), 1);
			}
			m_fetch_response_data.clear();
			m_fetch_response_data.shrink_to_fit();
		}
	}
	if (m_returnCode != CURLE_WRITE_ERROR)
		m_returnCode = (m_responseCode > 0) ? CURLE_OK : CURLE_COULDNT_CONNECT;
	return S_OK;

#else
	// Let us do the easy way. 
	CURL *curl = NULL;

	bool bShareCurlHandle = false;
	// we will reuse the same easy handle per thread
	if (GetProcessorWorkerData() && GetProcessorWorkerData()->GetCurlInterface())
	{
		curl = (CURL*)(GetProcessorWorkerData()->GetCurlInterface());
		bShareCurlHandle = true;
	}
	else
	{
		curl = curl_easy_init();
	}
	if (curl)
	{
		UpdateTime();

		std::unique_ptr<HttpDownload> download;
		if (m_needResumeDownload && !m_sSaveToFileName.empty() && !IsEnableDataStreaming() &&
			HttpDownload::IsHttp(m_url))
		{
			download = std::make_unique<HttpDownload>(m_url, m_sSaveToFileName);
			m_download = download.get();
			if (download->Ready()) download->LoadPrefix();
		}
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			m_nBytesReceived = m_lastDownloadSize = download ? download->Offset() : 0;
			SetCurlEasyOpt(curl);
			if (download && (!download->Ready() || !download->Configure(curl, m_pHttpHeaders)))
			{
				m_returnCode = CURLE_WRITE_ERROR;
				break;
			}
#if defined(PLATFORM_WINDOWS) && !defined(PARAENGINE_SERVER)
			if (!download && !m_options && !m_pFormPost && !m_pHttpHeaders && m_sRequestData.empty() &&
				m_sSaveToFileName.empty() && !IsEnableDataStreaming() && m_type == URL_REQUEST_HTTP_AUTO &&
				AssetCdn::IsAsset(m_url))
			{
				static AssetCdn::Routes routes;
				CURLcode firstError = CURLE_OK;
				const auto result = routes.Download([&](const std::string& address) {
					UpdateTime();
					auto received = AssetCdn::Fetch(curl, address, [&](CURL* request) { SetCurlEasyOpt(request); });
					if (received.code != CURLE_OK && firstError == CURLE_OK)
						firstError = received.code;
					return received;
				}, AssetCdn::ResolveAddresses, [&]() {
					return !IsAborted() && m_data.empty() && m_header.empty();
				});
				if (firstError != CURLE_OK)
				{
					const std::string diagnostic = "Asset CDN: initial curl=" + std::to_string(firstError) +
						" final curl=" + std::to_string(result.code) + " http=" + std::to_string(result.http) +
						" edge=" + result.address + "\n";
					CAsyncLoader::GetSingleton().log(CAsyncLoader::Log_Warn, diagnostic);
					OUTPUT_LOG("%s", diagnostic.c_str());
				}
				m_returnCode = result.code;
				m_responseCode = result.http;
			}
			else
#endif
			{
				m_returnCode = curl_easy_perform(curl);
				curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &m_responseCode);
			}
			if (!download) break;
			if (attempt == 0 && !IsAborted() && download->RetryFull(m_responseCode))
			{
				curl_easy_reset(curl);
				continue;
			}
			m_returnCode = download->Finish(IsAborted() ? CURLE_ABORTED_BY_CALLBACK : m_returnCode, m_responseCode);
			m_lastDownloadSize = download->Offset();
			m_nBytesReceived = download->Written();
			m_nTotalBytes = download->Expected() >= 0 ? download->Expected() : m_nBytesReceived;
			break;
		}
		m_download = nullptr;
		m_nStatus = CUrlProcessor::URL_REQUEST_COMPLETED;

		// SLEEP(2000);

		if (!bShareCurlHandle)
		{
			/* always cleanup */
			curl_easy_cleanup(curl);
		}
		else
		{
			curl_easy_reset(curl);
		}
		return S_OK;
	}
	return E_FAIL;
#endif
}

HRESULT ParaEngine::CUrlProcessor::CopyToResource()
{
	return S_OK;
}

void ParaEngine::CUrlProcessor::SetResourceError()
{
}


// Callback code follows the generated msg table on a new line. Legacy callbacks
// can supply their own semicolon, and Lua 5.1 rejects two consecutive delimiters.
void ParaEngine::CUrlProcessor::SetScriptCallback(const char* sCallback)
{
	if (sCallback)
	{

		m_sNPLStateName.clear();
		if (sCallback[0] == '(')
		{
			int i = 1;
			while ((sCallback[i] != ')') && (sCallback[i] != '\0'))
			{
				i++;
			}
			i++;
			if (sCallback[i - 1] != '\0')
			{
				m_sNPLCallback = sCallback + i;
			}
			if (i > 2 && !(i == 4 && (sCallback[1] == 'g') && (sCallback[2] == 'l')))
				m_sNPLStateName.assign(sCallback + 1, i - 2);
		}
		else
		{
			m_sNPLCallback = sCallback;
		}
	}
}

void ParaEngine::CUrlProcessor::SetSaveToFile(const char* filename)
{
	if (filename)
		m_sSaveToFileName = filename;
}

void ParaEngine::CUrlProcessor::SetUrl(const char* url)
{
	if (url)
		m_url = url;
}

void ParaEngine::CUrlProcessor::SetHeadersOnly()
{
	m_type = URL_REQUEST_HTTP_HEADERS_ONLY;
}

void ParaEngine::CUrlProcessor::SetForbidReuse(bool bForbidReuse)
{
	m_bForbidReuse = bForbidReuse;
}

void ParaEngine::CUrlProcessor::SetNeedResumeDownload(bool needResume)
{
	m_needResumeDownload = needResume;
}

int ParaEngine::CUrlProcessor::GetTotalBytes()
{
	//ParaEngine::Lock lock_(m_mutex);
	int nTotalBytes = m_nTotalBytes;
	return nTotalBytes;
}

int ParaEngine::CUrlProcessor::GetBytesReceived()
{
	//ParaEngine::Lock lock_(m_mutex);
	int nBytesReceived = m_nBytesReceived;
	return nBytesReceived;
}

void ParaEngine::CUrlProcessor::AddBytesReceived(int nByteCount)
{
	//ParaEngine::Lock lock_(m_mutex);
	m_nBytesReceived += nByteCount;

	if (m_pThreadLocalData)
	{
		m_pThreadLocalData->AddBytesProcessed(nByteCount);
	}
}

#ifndef __EMSCRIPTEN__
void ParaEngine::CUrlProcessor::SetCurlEasyOpt(CURL* handle)
{
	// reset data 
	m_data.clear();
	m_header.clear();
	m_nLastProgressTime = 0;
	curl_easy_setopt(handle, CURLOPT_URL, m_url.c_str());

	bool bIsSMTP = false;
	bool bIsCustomRequest = false;
	if (m_url.size() > 5 && m_url[0] == 's' && m_url[1] == 'm' && m_url[2] == 't' && m_url[3] == 'p')
	{
		// smtp protocol for sending email
		bIsSMTP = true;
	}

	bool bAllowSlowRequest = false;

	if (m_options)
	{
		for (auto iter = m_options->begin(); iter != m_options->end(); iter++)
		{
			const std::string& sKey = iter->first;
			if (sKey == "CURLOPT_USERNAME") {
				curl_easy_setopt(handle, CURLOPT_USERNAME, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_PASSWORD") {
				curl_easy_setopt(handle, CURLOPT_PASSWORD, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_PROXY") {
				curl_easy_setopt(handle, CURLOPT_PROXY, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_PROXYUSERPWD") {
				curl_easy_setopt(handle, CURLOPT_PROXYUSERPWD, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_CUSTOMREQUEST") {
				bIsCustomRequest = true;
				curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_SSLCERT") {
				curl_easy_setopt(handle, CURLOPT_SSLCERT, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_SSLKEY") {
				curl_easy_setopt(handle, CURLOPT_SSLKEY, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_SSLCERTPASSWD") {
				curl_easy_setopt(handle, CURLOPT_SSLCERTPASSWD, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_CAINFO") {
				curl_easy_setopt(handle, CURLOPT_CAINFO, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_CAPATH") {
				curl_easy_setopt(handle, CURLOPT_CAPATH, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_MAIL_FROM") {
				curl_easy_setopt(handle, CURLOPT_MAIL_FROM, iter->second.c_str());
			}
			else if (sKey == "CURLOPT_VERBOSE") {
				curl_easy_setopt(handle, CURLOPT_VERBOSE, iter->second.toInt());
			}
			else if (sKey == "CURLOPT_READDATA")
			{
				m_pUploadContext = new upload_context(iter->second.c_str(), ((const std::string&)(iter->second)).size());
				curl_easy_setopt(handle, CURLOPT_READFUNCTION, &CUrl_read_email_payload);
				curl_easy_setopt(handle, CURLOPT_READDATA, m_pUploadContext);
			}
			else if (sKey == "CURLOPT_UPLOAD") {
				curl_easy_setopt(handle, CURLOPT_UPLOAD, iter->second.toInt());
			}
			else if (sKey == "CURLOPT_MAIL_RCPT") {
				if (iter->second->isString())
					AppendHTTPHeader(iter->second.c_str());
				else if (iter->second->isTable())
				{
					for (auto iter2 = iter->second.index_begin(); iter2 != iter->second.index_end(); iter2++)
					{
						AppendHTTPHeader(iter2->second.c_str());
					}
				}
				curl_easy_setopt(handle, CURLOPT_MAIL_RCPT, m_pHttpHeaders);
			}
			else if (sKey == "CURLOPT_CONNECTTIMEOUT")
			{
				curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, iter->second.toInt());
				bAllowSlowRequest = true;
			}
			else if (sKey == "CURLOPT_TIMEOUT")
			{
				curl_easy_setopt(handle, CURLOPT_TIMEOUT, iter->second.toInt());
				bAllowSlowRequest = true;
			}
			else if (sKey == "CURLOPT_TCP_KEEPALIVE")
			{
				curl_easy_setopt(handle, CURLOPT_TCP_KEEPALIVE, iter->second.toInt());
				bAllowSlowRequest = true;
			}
			else if (sKey == "CURLOPT_LOW_SPEED_TIME")
			{
				curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, iter->second.toInt());
				bAllowSlowRequest = true;
			}
			else if (sKey == "CURLOPT_LOW_SPEED_LIMIT")
			{
				curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, iter->second.toInt());
				bAllowSlowRequest = true;
			}
			else if (sKey == "CURLOPT_ALLOW_SLOW_REQUEST")
			{
				bAllowSlowRequest = true;
			}
		}
	}

	/* Define our callback to get called when there's data to be written */
	curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, CUrl_write_data_callback);
	/* Set a pointer to our struct to pass to the callback */
	curl_easy_setopt(handle, CURLOPT_WRITEDATA, this);

	curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, CUrl_write_header_callback);
	curl_easy_setopt(handle, CURLOPT_HEADERDATA, this);

	/* Pass a long. Set to 1 to make the next transfer explicitly close the connection when done. Normally, libcurl keeps all connections alive when done with one transfer in case a succeeding one follows that can re-use them. */
	curl_easy_setopt(handle, CURLOPT_FORBID_REUSE, m_bForbidReuse ? 1 : 0);

	/* do not verify host */
	curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 0);
	curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 0);
	curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1);

	//curl_easy_setopt(handle,CURLOPT_CAINFO, NULL);
	//curl_easy_setopt(handle,CURLOPT_CAPATH, NULL); 

	/**
	Pass a long. It should contain the maximum time in seconds that you allow the connection to the server to take.
	This only limits the connection phase, once it has connected, this option is of no more use. Set to zero to disable
	connection timeout (it will then only timeout on the system's internal timeouts). See also the CURLOPT_TIMEOUT option
	*/

	if (!bAllowSlowRequest)
	{
		/* abort if slower than 30 bytes/sec during 10 seconds */
		curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 10L);
		curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 30L);
		// time allowed to connect to server, usually to resolve DNS and connect via IP. This can sometimes be very long on mobile devices on first use. 
		curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 20);
	}

	// progress callback is only used to terminate the url progress
	curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0);
	curl_easy_setopt(handle, CURLOPT_PROGRESSFUNCTION, CUrl_progress_callback);
	curl_easy_setopt(handle, CURLOPT_PROGRESSDATA, this);
	/* enable all supported built-in compressions */
	curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");

	// The official doc says if multi-threaded use, this one should be set to 1. otherwise it may crash on certain conditions. 
	curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1);

	if (bIsSMTP)
	{

	}
	else
	{
		// any http headers
		curl_easy_setopt(handle, CURLOPT_HTTPHEADER, m_pHttpHeaders);
		// form if any. 
		curl_easy_setopt(handle, CURLOPT_HTTPPOST, m_pFormPost);
		if (!bIsCustomRequest) {
			curl_easy_setopt(handle, CURLOPT_HTTPGET, m_pFormPost ? 0 : 1);
		}

		if (m_pFormPost == 0 && !m_sRequestData.empty())
		{
			curl_easy_setopt(handle, CURLOPT_POSTFIELDS, m_sRequestData.c_str());
			curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, m_sRequestData.size());
		}
		curl_easy_setopt(handle, CURLOPT_NOBODY, (m_type == URL_REQUEST_HTTP_HEADERS_ONLY) ? 1 : 0);
	}
}
#endif

size_t ParaEngine::CUrlProcessor::CUrl_read_email_payload(void *ptr, size_t size, size_t nmemb, void *userp)
{
	upload_context *upload_ctx = (upload_context*)userp;
	const char *data;

	if ((size == 0) || (nmemb == 0) || ((size*nmemb) < 1)) {
		return 0;
	}

	if (upload_ctx->m_pData && upload_ctx->m_nBytesSent < upload_ctx->m_nDataSize)
	{
		data = upload_ctx->m_pData + upload_ctx->m_nBytesSent;
		int len = size * nmemb;
		if (len > (upload_ctx->m_nDataSize - upload_ctx->m_nBytesSent))
		{
			len = upload_ctx->m_nDataSize - upload_ctx->m_nBytesSent;
		}
		memcpy(ptr, data, len);
		upload_ctx->m_nBytesSent += len;
		return len;
	}
	return 0;
}

size_t ParaEngine::CUrlProcessor::write_data_callback(void *buffer, size_t size, size_t nmemb)
{
	UpdateTime();
	if (IsAborted() || (size && nmemb > INT_MAX / size)) return 0;
	int nByteCount = (int)(size * nmemb);
	if (nByteCount > 0)
	{
		if (m_sSaveToFileName.empty())
		{
			// save to memory if no disk file name is provided
			if (m_data.size() > static_cast<size_t>(INT_MAX - nByteCount)) return 0;
			int nOldSize = (int)m_data.size();
			m_data.resize(nOldSize + nByteCount);
			memcpy(&(m_data[nOldSize]), buffer, nByteCount);
		}
#ifndef __EMSCRIPTEN__
		else if (m_download)
		{
			if (!m_download->Write(buffer, nByteCount)) return 0;
			if (m_lastDownloadSize != m_download->Offset())
				m_nBytesReceived = m_lastDownloadSize = m_download->Offset();
		}
#endif
		else
		{
			if (!m_pFile)
			{
				m_pFile = new CParaFile();
				if (!m_pFile->CreateNewFile(m_sSaveToFileName.c_str(), true))
				{
					m_returnCode = CURLE_WRITE_ERROR;
					return 0;
				}
			}
			if (m_pFile->write((const char*)buffer, nByteCount) != nByteCount)
			{
				m_returnCode = CURLE_WRITE_ERROR;
				return 0;
			}
		}
		AddBytesReceived(nByteCount);
		if (IsEnableDataStreaming())
		{
			if (!m_sNPLCallback.empty())
			{
				NPL::CNPLWriter writer;
				writer.WriteName("msg");
				writer.BeginTable();

				if (!m_header.empty() && m_data.size() == nByteCount)
				{
					// include http response headers ONLY for the first callback.
					writer.WriteName("header");
					writer.WriteValue((const char*)(&(m_header[0])), (int)m_header.size());
				}

				writer.WriteName("data");
				writer.WriteValue((const char*)(buffer), (int)nByteCount, true);

				writer.WriteName("type");
				writer.WriteValue("stream");
				writer.EndTable();
				writer.Append("\n");
				writer.Append(m_sNPLCallback.c_str());
				InvokeCallbackScript(writer.ToString().c_str(), (int)(writer.ToString().size()));
			}
		}
		// just for testing: remove this, dump to debug. 
		// ParaEngine::CLogger::GetSingleton().Write((const char*)buffer, (int)nByteCount);
	}
	// SLEEP(200);
	if (IsAborted())
		return 0;
	return nByteCount;
}

// An allocation failure must unwind through our callback, never through
// libcurl: its easy handle belongs to this worker and will be reused.
size_t ParaEngine::CUrlProcessor::CUrl_write_data_callback(void *buffer, size_t size, size_t nmemb, void *stream)
{
	auto* task = static_cast<CUrlProcessor*>(stream);
	try
	{
		return task ? task->write_data_callback(buffer, size, nmemb) : 0;
	}
	catch (const std::bad_alloc&)
	{
		return 0;
	}
}

int ParaEngine::CUrlProcessor::CUrl_progress_callback(void *clientp, double dltotal, double dlnow, double ultotal, double ulnow)
{
	try
	{
		if (CAsyncLoader::GetSingleton().interruption_requested()) return -1;
		auto* task = static_cast<CUrlProcessor*>(clientp);
		if (task && task->IsAborted()) return -1;
		if (task && task->IsEnableProgressUpdate())
			return task->progress_callback(dltotal, dlnow, ultotal, ulnow);
		return 0;
	}
	catch (const std::bad_alloc&)
	{
		return -1;
	}
}

int ParaEngine::CUrlProcessor::progress_callback(double dltotal, double dlnow, double ultotal, double ulnow)
{
#ifndef __EMSCRIPTEN__
	// Wait for validation before advertising a prefix. A 200 response to Range
	// starts at zero, and discarded 206/416 bodies make no progress.
	if (m_download && !m_download->HasBody()) return 0;
#endif
	if (m_needResumeDownload && dltotal <= 0)
	{
		return 0;
	}
	DWORD nCurTime = ::GetTickCount();
	const int nMinProgressCallbackInterval = 500;
	if ((nCurTime - m_nLastProgressTime) > nMinProgressCallbackInterval)
	{
		m_nLastProgressTime = nCurTime;
		// OUTPUT_LOG("file %s: %d/%d \n", m_url.c_str(), (int)dlnow, (int)dltotal);
		if (!m_sNPLCallback.empty())
		{
			NPL::CNPLWriter writer;
			writer.WriteName("msg");
			writer.BeginTable();
			if (!m_sSaveToFileName.empty())
			{
				if (m_needResumeDownload)
				{
					dltotal += m_lastDownloadSize;
					dlnow += m_lastDownloadSize;
				}
				// if a disk file name is specified, we shall also insert following field info to the message struct. 
				// {DownloadState=""|"complete"|"terminated", totalFileSize=number, currentFileSize=number, PercentDone=number}
				writer.WriteName("DownloadState");
				writer.WriteValue("");
				writer.WriteName("totalFileSize");
				writer.WriteValue((int)dltotal);
				writer.WriteName("currentFileSize");
				writer.WriteValue((int)dlnow);
				writer.WriteName("PercentDone");
				writer.WriteValue(dltotal > 0 ? (float)(dlnow / dltotal) : 0.f);
				writer.WriteName("resumeFrom");
				writer.WriteValue((int)m_lastDownloadSize);
			}
			writer.EndTable();
			writer.Append("\n");
			writer.Append(m_sNPLCallback.c_str());

			InvokeCallbackScript(writer.ToString().c_str(), (int)(writer.ToString().size()));
		}
	}
	return 0;
}

size_t ParaEngine::CUrlProcessor::write_header_callback(void *buffer, size_t size, size_t nmemb)
{
	UpdateTime();
	if (size && nmemb > INT_MAX / size) return 0;
	int nByteCount = (int)size*(int)nmemb;
	if (nByteCount > 0)
	{
#ifndef __EMSCRIPTEN__
		if (m_download) m_download->Header(std::string_view((const char*)buffer, nByteCount));
#endif
		if (m_header.size() > static_cast<size_t>(INT_MAX - nByteCount)) return 0;
		int nOldSize = (int)m_header.size();
		m_header.resize(nOldSize + nByteCount);
		memcpy(&(m_header[nOldSize]), buffer, nByteCount);
	}
	if (IsAborted())
		return -1;
	return nByteCount;
}

size_t ParaEngine::CUrlProcessor::CUrl_write_header_callback(void *buffer, size_t size, size_t nmemb, void *stream)
{
	auto* task = static_cast<CUrlProcessor*>(stream);
	try
	{
		return task ? task->write_header_callback(buffer, size, nmemb) : 0;
	}
	catch (const std::bad_alloc&)
	{
		return 0;
	}
}

void ParaEngine::CUrlProcessor::CompleteTask()
{
	// complete the request, call the callback and delete the task and free the handle
#ifdef _DEBUG
	OUTPUT_LOG("-->: URL request task %s completed \n", m_url.c_str());
#endif
	CAsyncLoader::GetSingleton().RemovePendingRequest(m_url.c_str());
	if (m_pFile)
	{
		if (!m_pFile->CloseChecked()) m_returnCode = CURLE_WRITE_ERROR;
		SAFE_DELETE(m_pFile);
	}

	if (!m_sNPLCallback.empty())
	{
		NPL::CNPLWriter writer;
		writer.WriteName("msg");
		writer.BeginTable();

		if (!m_header.empty())
		{
			writer.WriteName("header");
			writer.WriteValue((const char*)(&(m_header[0])), (int)m_header.size());
		}

		if (IsEnableDataStreaming())
		{
			// indicate end of stream
			writer.WriteName("data");
			writer.WriteValue("");

			writer.WriteName("type");
			writer.WriteValue("stream");
		}
		else if (!m_data.empty())
		{
			writer.WriteName("data");
			writer.WriteValue((const char*)(&(m_data[0])), (int)m_data.size());
		}

		if (!m_sSaveToFileName.empty())
		{
			// if a disk file name is specified, we shall also insert following field info to the message struct. 
			// {DownloadState=""|"complete"|"terminated", totalFileSize=number, currentFileSize=number, PercentDone=number}
			writer.WriteName("DownloadState");
			const bool complete = (m_responseCode == 200 || (m_needResumeDownload && m_responseCode == 206)) && m_returnCode == CURLE_OK;
			if (complete)
			{
				writer.WriteValue("complete");
				string sTmp = string("NPL.AsyncDownload Completed:") + m_url + "\n";
				CAsyncLoader::GetSingleton().log(sTmp);
			}
			else
			{
				writer.WriteValue("terminated");
				string sTmp = string("NPL.AsyncDownload Failed:") + m_url + "\n";
				CAsyncLoader::GetSingleton().log(sTmp);
			}
			writer.WriteName("totalFileSize");
			writer.WriteValue(m_nTotalBytes > 0 ? m_nTotalBytes : m_nBytesReceived);
			writer.WriteName("currentFileSize");
			writer.WriteValue(m_nBytesReceived);
			writer.WriteName("PercentDone");
			writer.WriteValue(complete ? 100 : 0);
			writer.WriteName("resumeFrom");
			writer.WriteValue((int)m_lastDownloadSize);
		}


		writer.WriteName("code");
		writer.WriteValue(m_returnCode);
		writer.WriteName("rcode");
		writer.WriteValue(m_responseCode);
		writer.EndTable();
		writer.Append("\n");
		writer.Append(m_sNPLCallback.c_str());

		InvokeCallbackScript(writer.ToString().c_str(), (int)(writer.ToString().size()));
	}
	if (m_pfuncCallBack)
	{
		m_pfuncCallBack(m_returnCode, this, this->m_pUserData);
	}
}

void ParaEngine::CUrlProcessor::AppendHTTPHeader(const char* text)
{
#ifdef __EMSCRIPTEN__
	if (!text) return;
	std::string header = text;
	auto pos = header.find(':');
	if (pos != string::npos)
	{
		auto trimStr = [](std::string s) {
			size_t start = s.find_first_not_of(" \t\r\n");
			if (start == std::string::npos) return std::string();
			size_t end = s.find_last_not_of(" \t\r\n");
			return s.substr(start, end - start + 1);
		};
		std::string key = trimStr(header.substr(0, pos));
		std::string value = trimStr(header.substr(pos + 1));
		if (key.empty()) return;
		std::string keyLower = key;
		for (char& ch : keyLower) {
			if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
		}
		// Skip browser-forbidden request headers in XHR / Fetch
		if (keyLower == "user-agent" || keyLower == "host" || keyLower == "content-length" ||
			keyLower == "connection" || keyLower == "accept-encoding")
		{
			return;
		}
		m_request_headers.push_back(key);
		m_request_headers.push_back(value);
	}
#else
	if (text != 0) m_pHttpHeaders = curl_slist_append(m_pHttpHeaders, text);
#endif
}

CURLFORMcode ParaEngine::CUrlProcessor::AppendFormParam(const char* name, const char* value)
{
#ifndef __EMSCRIPTEN__
	return curl_formadd(&m_pFormPost, &m_pFormLast, CURLFORM_COPYNAME, name, CURLFORM_COPYCONTENTS, value, CURLFORM_END);
#else
	return CURL_FORMADD_OK;
#endif
}

CURLFORMcode ParaEngine::CUrlProcessor::AppendFormParam(const char* name, const char* type, const char* file, const char* data, int datalen, bool bCacheData)
{
#ifndef __EMSCRIPTEN__
	CURLFORMcode rc = CURL_FORMADD_OK;
	if (bCacheData)
	{
		data = CopyRequestData(data, datalen);
	}

	/* file upload */
	if ((file != NULL) && (data == NULL))
	{
		rc = (type == NULL) ?
			curl_formadd(&m_pFormPost, &m_pFormLast, CURLFORM_COPYNAME, name,
				CURLFORM_FILE, file, CURLFORM_END) :
			curl_formadd(&m_pFormPost, &m_pFormLast, CURLFORM_COPYNAME, name,
				CURLFORM_FILE, file,
				CURLFORM_CONTENTTYPE, type, CURLFORM_END);
	}
	/* data field */
	else if ((file != NULL) && (data != NULL))
	{
		/* Add a buffer to upload */
		rc = (type != NULL) ?
			curl_formadd(&m_pFormPost, &m_pFormLast,
				CURLFORM_COPYNAME, name,
				CURLFORM_BUFFER, file, CURLFORM_BUFFERPTR, data, CURLFORM_BUFFERLENGTH, datalen,
				CURLFORM_CONTENTTYPE, type,
				CURLFORM_END) :
			curl_formadd(&m_pFormPost, &m_pFormLast,
				CURLFORM_COPYNAME, name,
				CURLFORM_BUFFER, file, CURLFORM_BUFFERPTR, data, CURLFORM_BUFFERLENGTH, datalen,
				CURLFORM_END);
	}
	else
	{
		OUTPUT_LOG("warning: Mandatory: \"file\" \n");
	}
	if (rc != CURL_FORMADD_OK)
	{
		OUTPUT_LOG("warning:  cannot add form: %d \n", rc);
	}
	return rc;
#else
	return CURL_FORMADD_OK;
#endif
}

void ParaEngine::CUrlProcessor::SetCallBack(URL_LOADER_CALLBACK pFuncCallback, CUrlProcessorUserData* pUserData, bool bDeleteUserData)
{
	m_pfuncCallBack = pFuncCallback;
	m_pUserData = pUserData;
	m_nUserDataType = bDeleteUserData ? 1 : 0;
}

bool ParaEngine::CUrlProcessor::IsTimedOut(DWORD nCurrentTime)
{
	return ((m_nStartTime + m_nTimeOutTime) < nCurrentTime);
}

DWORD ParaEngine::CUrlProcessor::UpdateTime()
{
	m_nStartTime = ::GetTickCount();
	return m_nStartTime;
}

void ParaEngine::CUrlProcessor::SetTimeOut(int nMilliSeconds)
{
	m_nTimeOutTime = nMilliSeconds;
}

int ParaEngine::CUrlProcessor::GetTimeOut()
{
	return m_nTimeOutTime;
}

bool ParaEngine::CUrlProcessor::IsEnableProgressUpdate() const
{
	return m_bEnableProgressUpdate;
}

void ParaEngine::CUrlProcessor::SetEnableProgressUpdate(bool val)
{
	m_bEnableProgressUpdate = val;
}

bool ParaEngine::CUrlProcessor::IsEnableDataStreaming() const
{
	return m_bEnableDataStreaming;
}

void ParaEngine::CUrlProcessor::SetEnableDataStreaming(bool val)
{
	m_bEnableDataStreaming = val;
}

const char* ParaEngine::CUrlProcessor::CopyRequestData(const char* pData, int nLength)
{
	if (!m_sRequestData.empty())
	{
		OUTPUT_LOG("error: only one copied data can be used in url request\n");
		// TODO: i may need an array of m_sRequestData to store multiple copied request data. 
	}
	m_sRequestData = std::string(pData, nLength);
	return m_sRequestData.c_str();
}

NPL::NPLObjectProxy& ParaEngine::CUrlProcessor::GetOptions()
{
	if (!m_options)
	{
		m_options.reset(new NPL::NPLObjectProxy());
	}
	return *(m_options.get());
}

bool ParaEngine::CUrlProcessor::IsSyncCallbackMode() const
{
	return m_bIsSyncCallbackMode;
}

void ParaEngine::CUrlProcessor::SetSyncCallbackMode(bool val)
{
	m_bIsSyncCallbackMode = val;
}

int ParaEngine::CUrlProcessor::InvokeCallbackScript(const char* sCode, int nLength)
{
	if (!IsSyncCallbackMode())
	{
		NPL::NPLRuntimeState_ptr pState = CGlobals::GetNPLRuntime()->GetRuntimeState(m_sNPLStateName);
		if (pState)
		{
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
			// Keep the normal local FIFO. Only mark file callbacks, never
			// generic web requests, synchronous callbacks or arbitrary scripts.
			if (!m_sSaveToFileName.empty() && sCode && nLength > 0)
			{
				NPL::NPLMessage_ptr message(new NPL::NPLMessage());
				message->m_type = NPL::MSG_TYPE_DOWNLOAD_CALLBACK;
				message->m_code.append(sCode, nLength);
				return pState->Activate_async(message);
			}
#endif
			return pState->activate(NULL, sCode, nLength);
		}
	}
	else
	{
		NPL::NPLRuntimeState_ptr pState = CGlobals::GetNPLRuntime()->GetRuntimeState(m_sNPLStateName);
		if (pState)
		{
			pState->DoString(sCode, nLength);
		}
	}
	return S_OK;
}

void ParaEngine::CUrlProcessor::SetAbortController(std::shared_ptr<AbortController> controller)
{
	m_abortController = controller;
}

bool ParaEngine::CUrlProcessor::IsAborted() const
{
	if ((m_abortController && m_abortController->isAborted()) || CAsyncLoader::GetSingleton().interruption_requested())
		return true;
	return false;
}
