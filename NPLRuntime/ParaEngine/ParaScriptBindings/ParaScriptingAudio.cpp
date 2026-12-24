//-----------------------------------------------------------------------------
// Class:	ParaAudio
// Authors:	LiXizhi
// Emails:	lixizhi@paraengine.com
// Company: ParaEngine Co.
// Date:	2010.6.27
// Desc: 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "ParaScriptingAudio.h"
#include "AudioEngine2.h"
#include "AudioCaptureResampler.h"
#include "util/MidiMsg.h"
#include "MCIController.h"
#include <boost/algorithm/string/predicate.hpp>

using namespace ParaEngine;
using namespace ParaScripting;

bool ParaAudio::IsAudioEngineEnabled()
{
	return CAudioEngine2::GetInstance()->IsAudioEngineEnabled();
}

void ParaAudio::EnableAudioEngine(bool bEnable)
{
	CAudioEngine2::GetInstance()->EnableAudioEngine(bEnable);
}

void ParaAudio::SetVolume(float fVolume)
{
	CAudioEngine2::GetInstance()->SetGlobalVolume(fVolume);
}

float ParaAudio::GetVolume()
{
	return CAudioEngine2::GetInstance()->GetGlobalVolume();
}

int ParaScripting::ParaAudio::PlayMidiMsg(DWORD dwMsg)
{
	return CMidiMsg::GetSingleton().PlayMidiMsg(dwMsg);
}

int ParaScripting::ParaAudio::StopMidiMsg(int channel)
{
	return CMidiMsg::GetSingleton().StopMidiMsg(channel);
}

int ParaScripting::ParaAudio::StopMidiMsg0()
{
	return CMidiMsg::GetSingleton().StopMidiMsg(0);
}

namespace {
bool IsMidiFile(const std::string& filename)
{
	std::string ext = CParaFile::GetFileExtension(filename);
	return boost::iequals(ext, "mid") || boost::iequals(ext, "midi");
}
}

bool ParaAudio::PlayWaveFile(const char* szWavePath, int nLoopCount)
{
	const std::string filename = szWavePath ? szWavePath : "";
	if (filename.empty() || IsMidiFile(filename))
		return CMidiMsg::PlayMidiFile(filename, nLoopCount);
	return SUCCEEDED(CAudioEngine2::GetInstance()->PlayWaveFile(szWavePath, nLoopCount > 0));
}

bool ParaAudio::PlayWaveFile1(const char* szWavePath)
{
	return PlayWaveFile(szWavePath, 0);
}

bool ParaAudio::StopWaveFile(const char* szWavePath, bool bImmediateStop)
{
	if (!szWavePath)
		return false;
	if (IsMidiFile(szWavePath))
		return CMidiMsg::GetSingleton().StopMidiFile(szWavePath, bImmediateStop);
	if (FAILED(CAudioEngine2::GetInstance()->StopWaveFile(szWavePath, bImmediateStop ? AUDIO_FLAG_STOP_IMMEDIATE : AUDIO_FLAG_STOP_RELEASE)))
	{
		return false;
	}
	return true;
}

bool ParaAudio::StopWaveFile1(const char* szWavePath)
{
	return StopWaveFile(szWavePath, true);
}

bool ParaAudio::ReleaseWaveFile(const char* szWavePath)
{
	if (!szWavePath)
		return false;
	if (IsMidiFile(szWavePath))
		return CMidiMsg::GetSingleton().StopMidiFile(szWavePath, true);
	if (FAILED(CAudioEngine2::GetInstance()->ReleaseWaveFile(szWavePath)))
	{
		return false;
	}
	return true;
}

ParaAudioSource ParaAudio::Create(const char* sName, const char* sWavePath, bool bStream)
{
	if (!sName)
		return ParaAudioSource();
	CAudioSource2_ptr ptr = CAudioEngine2::GetInstance()->Create(sName, sWavePath ? sWavePath : "", bStream);
	return ParaAudioSource(ptr);
}

ParaAudioSource ParaAudio::Get(const char* sName)
{
	if (!sName)
		return ParaAudioSource();
	CAudioSource2_ptr ptr = CAudioEngine2::GetInstance()->Get(sName);
	return ParaAudioSource(ptr);
}

ParaAudioSource ParaAudio::CreateGet(const char* sName, const char* sWavePath, bool bStream)
{
	if (!sName)
		return ParaAudioSource();
	CAudioSource2_ptr ptr = CAudioEngine2::GetInstance()->CreateGet(sName, sWavePath ? sWavePath : "", bStream);
	return ParaAudioSource(ptr);
}

void ParaScripting::ParaAudio::SetDistanceModel(int eDistModel)
{
	return CAudioEngine2::GetInstance()->SetDistanceModel((ParaAudioDistanceModelEnum)eDistModel);
}

namespace {
	AudioCaptureResampler g_captureResampler;
}

bool ParaScripting::ParaAudio::StartRecording()
{
	g_captureResampler.Reset();
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		return pAutoCapture->beginCapture();
	}
	return false;
}

const std::string& ParaScripting::ParaAudio::GetCapturedAudio(int nMaxSize)
{
	static std::string data;
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		if (!pAutoCapture->isUpdateThreadRunning())
		{
			pAutoCapture->updateCaptureBuffer(true);
		}
		int nSize = static_cast<int>(pAutoCapture->getCurrentCapturedAudioSize());
		if (nSize > 0)
		{
			const int frameBytes = (std::max)(1, static_cast<int>(pAutoCapture->getSampleSize()));
			if (nMaxSize > 0 && nSize > nMaxSize)
			{
				nSize = (nMaxSize / frameBytes) * frameBytes;
				if (nSize <= 0)
					nSize = frameBytes;
			}
			else
			{
				nSize = (nSize / frameBytes) * frameBytes;
			}
			if (nSize > 0)
			{
				data.resize(static_cast<size_t>(nSize));
				const unsigned int nReadSize = pAutoCapture->getCapturedAudio(&(data[0]), static_cast<unsigned int>(nSize));
				data.resize(static_cast<size_t>(nReadSize));
				return data;
			}
		}
	}
	data.clear();
	return data;
}

const std::string& ParaScripting::ParaAudio::GetCapturedAudioPCM16(int nTargetFrequency, int nMaxSamples)
{
	static std::string pcmOut;
	static std::string rawScratch;
	pcmOut.clear();

	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (!pAutoCapture)
	{
		return pcmOut;
	}

	if (!pAutoCapture->isUpdateThreadRunning())
	{
		pAutoCapture->updateCaptureBuffer(true);
	}

	const ParaAudioFormats format = pAutoCapture->getFormat();
	const int srcRate = static_cast<int>(pAutoCapture->getFrequency());
	const int dstRate = (nTargetFrequency > 0) ? nTargetFrequency : 16000;
	const size_t frameBytes = AudioCaptureResampler::BytesPerFrame(format);

	size_t availBytes = static_cast<size_t>(pAutoCapture->getCurrentCapturedAudioSize());
	availBytes = (availBytes / frameBytes) * frameBytes;
	if (nMaxSamples > 0)
	{
		const size_t maxBytes = static_cast<size_t>(nMaxSamples) * frameBytes;
		if (availBytes > maxBytes)
		{
			availBytes = maxBytes;
		}
	}

	if (availBytes == 0U || srcRate <= 0)
	{
		return pcmOut;
	}

	rawScratch.resize(availBytes);
	const unsigned int nRead = pAutoCapture->getCapturedAudio(&rawScratch[0], static_cast<unsigned int>(availBytes));
	if (nRead == 0U)
	{
		return pcmOut;
	}

	g_captureResampler.ProcessRawBytes(
		rawScratch.data(),
		static_cast<size_t>(nRead),
		format,
		srcRate,
		dstRate,
		pcmOut);
	return pcmOut;
}

const std::string& ParaScripting::ParaAudio::GetCapturedAudioPCM16_1(int nTargetFrequency)
{
	return GetCapturedAudioPCM16(nTargetFrequency, -1);
}

int ParaScripting::ParaAudio::GetCaptureFrequency()
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		const int freq = static_cast<int>(pAutoCapture->getFrequency());
		if (freq > 0)
			return freq;
	}
	return CAudioEngine2::GetInstance()->GetCaptureFrequency();
}

int ParaScripting::ParaAudio::GetCaptureChannels()
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		return AudioCaptureResampler::ChannelsForFormat(pAutoCapture->getFormat());
	}
	return 1;
}

int ParaScripting::ParaAudio::GetCaptureBitsPerSample()
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		return AudioCaptureResampler::BitsPerSampleForFormat(pAutoCapture->getFormat());
	}
	return 16;
}

void ParaScripting::ParaAudio::StopRecording()
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture)
	{
		pAutoCapture->stopCapture();
	}
}

bool ParaScripting::ParaAudio::SaveRecording(const char* szWavePath)
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture && szWavePath)
	{
		auto sFileExtension = CParaFile::GetFileExtension(szWavePath);
		if (sFileExtension == "ogg" || sFileExtension == "wav")
		{
			return pAutoCapture->saveToFile(szWavePath, CAudioEngine2::GetInstance()->GetCaptureAudioQuality()) != 0;
		}
		else
		{
			auto nSize = pAutoCapture->getCurrentCapturedAudioSize();
			if (nSize > 0)
			{
				std::vector<char> data;
				data.resize(nSize);
				if (pAutoCapture->getCapturedAudio(&(data[0]), nSize) == nSize)
				{
					bool bSucceed = false;
					CParaFile file;
					if (file.CreateNewFile(szWavePath, false))
					{
						const int written = file.WriteString(&(data[0]), nSize);
						bSucceed = file.CloseChecked() && written == nSize;
					}
					return bSucceed;
				}
			}
		}
	}
	return false;
}

bool ParaScripting::ParaAudio::SaveRecording2(const char* szWavePath, const char* pBuffer, int nSize)
{
	auto pAutoCapture = CAudioEngine2::GetInstance()->CreateGetAudioCapture();
	if (pAutoCapture && szWavePath)
	{
		auto sFileExtension = CParaFile::GetFileExtension(szWavePath);
		if (sFileExtension == "ogg" || sFileExtension == "wav")
		{
			return pAutoCapture->saveToFile(szWavePath, pBuffer, nSize, CAudioEngine2::GetInstance()->GetCaptureAudioQuality()) != 0;
		}
	}
	return false;
}

/////////////////////////////////////////////////////////////////////////
//
// Audio Source Functions
//
//////////////////////////////////////////////////////////////////////////

bool ParaScripting::ParaAudioSource::IsValid() const
{
	return (m_pAudioSource && m_pAudioSource->m_pSource);
}


void ParaScripting::ParaAudioSource::release()
{
	CAudioEngine2::GetInstance()->release(m_pAudioSource);
}


const char* ParaScripting::ParaAudioSource::GetName()
{
	if (m_pAudioSource)
	{
		return m_pAudioSource->GetName().c_str();
	}
	return CGlobals::GetString(0).c_str();
}

bool ParaScripting::ParaAudioSource::play()
{
	if (m_pAudioSource)
	{
		return m_pAudioSource->play();
	}
	return false;
}

bool ParaScripting::ParaAudioSource::play2d(bool toLoop)
{
	if (m_pAudioSource)
	{
		return m_pAudioSource->play2d(toLoop);
	}
	return false;
}

bool ParaScripting::ParaAudioSource::play3d(float x, float y, float z, float soundstr, bool toLoop)
{
	if (m_pAudioSource)
	{
		return m_pAudioSource->play3d(PARAVECTOR3(x, y, z), soundstr, toLoop);
	}
	return false;
}

void ParaScripting::ParaAudioSource::pause()
{
	if (m_pAudioSource)
	{
		m_pAudioSource->pause();
	}
}

void ParaScripting::ParaAudioSource::stop()
{
	if (m_pAudioSource)
	{
		m_pAudioSource->stop();
	}
}

void ParaScripting::ParaAudioSource::loop(bool toLoop)
{
	if (m_pAudioSource)
	{
		m_pAudioSource->loop(toLoop);
	}
}

bool ParaScripting::ParaAudioSource::seek(float seconds, bool relative)
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->seek(seconds, relative);
	}
	return false;
}

float ParaScripting::ParaAudioSource::getTotalAudioTime()
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getTotalAudioTime();
	}
	return 0.f;
}

int ParaScripting::ParaAudioSource::getTotalAudioSize()
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getTotalAudioSize();
	}
	return 0;
}

float ParaScripting::ParaAudioSource::getCurrentAudioTime()
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getCurrentAudioTime();
	}
	return 0.f;
}

int ParaScripting::ParaAudioSource::getCurrentAudioPosition()
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getCurrentAudioPosition();
	}
	return 0;
}

bool ParaScripting::ParaAudioSource::isValid() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->isValid();
	}
	return false;
}

bool ParaScripting::ParaAudioSource::isPlaying() const
{
	if (m_pAudioSource)
	{
		return m_pAudioSource->IsPlaying();
	}
	return false;
}

bool ParaScripting::ParaAudioSource::isPaused() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->isPaused();
	}
	return true;
}

bool ParaScripting::ParaAudioSource::isStopped() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->isStopped();
	}
	return true;
}

bool ParaScripting::ParaAudioSource::isLooping() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->isLooping();
	}
	return false;
}

void ParaScripting::ParaAudioSource::setPosition(float x, float y, float z)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setPosition(PARAVECTOR3(x, y, z));
	}
}

void ParaScripting::ParaAudioSource::setVelocity(float x, float y, float z)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setVelocity(PARAVECTOR3(x, y, z));
	}
}

void ParaScripting::ParaAudioSource::setDirection(float x, float y, float z)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setDirection(PARAVECTOR3(x, y, z));
	}
}

void ParaScripting::ParaAudioSource::setRolloffFactor(float rolloff)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setRolloffFactor(rolloff);
	}
}

void ParaScripting::ParaAudioSource::setStrength(float soundstrength)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setStrength(soundstrength);
	}
}

void ParaScripting::ParaAudioSource::setMinDistance(float minDistance)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setMinDistance(minDistance);
	}
}

void ParaScripting::ParaAudioSource::setMaxDistance(float maxDistance)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setMaxDistance(maxDistance);
	}
}

void ParaScripting::ParaAudioSource::setPitch(float pitch)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setPitch(pitch);
	}
}

void ParaScripting::ParaAudioSource::setVolume(float volume)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setVolume(volume);
	}
}

void ParaScripting::ParaAudioSource::setMinVolume(float minVolume)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setMinVolume(minVolume);
	}
}

void ParaScripting::ParaAudioSource::setMaxVolume(float maxVolume)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setMaxVolume(maxVolume);
	}
}

void ParaScripting::ParaAudioSource::setInnerConeAngle(float innerAngle)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setInnerConeAngle(innerAngle);
	}
}

void ParaScripting::ParaAudioSource::setOuterConeAngle(float outerAngle)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setOuterConeAngle(outerAngle);
	}
}

void ParaScripting::ParaAudioSource::setOuterConeVolume(float outerVolume)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->setOuterConeVolume(outerVolume);
	}
}

void ParaScripting::ParaAudioSource::move(float x, float y, float z)
{
	if (IsValid())
	{
		m_pAudioSource->m_pSource->move(PARAVECTOR3(x, y, z));
	}
}

void ParaScripting::ParaAudioSource::getPosition(float& x, float& y, float& z) const
{
	if (IsValid())
	{
		PARAVECTOR3 v = m_pAudioSource->m_pSource->getPosition();
		x = v.x;
		y = v.y;
		z = v.z;
	}
}

void ParaScripting::ParaAudioSource::getVelocity(float& x, float& y, float& z) const
{
	if (IsValid())
	{
		PARAVECTOR3 v = m_pAudioSource->m_pSource->getVelocity();
		x = v.x;
		y = v.y;
		z = v.z;
	}
}

void ParaScripting::ParaAudioSource::getDirection(float& x, float& y, float& z) const
{
	if (IsValid())
	{
		PARAVECTOR3 v = m_pAudioSource->m_pSource->getDirection();
		x = v.x;
		y = v.y;
		z = v.z;
	}
}

float ParaScripting::ParaAudioSource::getRolloffFactor() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getRolloffFactor();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getStrength() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getStrength();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getMinDistance() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getMinDistance();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getMaxDistance() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getMaxDistance();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getPitch() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getPitch();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getVolume() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getVolume();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getMinVolume() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getMinVolume();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getMaxVolume() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getMaxVolume();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getInnerConeAngle() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getInnerConeAngle();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getOuterConeAngle() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getOuterConeAngle();
	}
	return 0.f;
}

float ParaScripting::ParaAudioSource::getOuterConeVolume() const
{
	if (IsValid())
	{
		return m_pAudioSource->m_pSource->getOuterConeVolume();
	}
	return 0.f;
}
