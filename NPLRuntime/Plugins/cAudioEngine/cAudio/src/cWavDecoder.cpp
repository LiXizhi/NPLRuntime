// Copyright (c) 2008-2011 Raynaldo (Wildicv) Rivera, Joshua (Dark_Kilauea) Jones, Murat (wolfmanfx) Sari
// This file is part of the "cAudio Engine"
// For conditions of distribution and use, see copyright notice in cAudio.h

#include "cWavDecoder.h"
#include <string.h>
#include <algorithm>

#if CAUDIO_COMPILE_WITH_WAV_DECODER == 1

namespace cAudio
{
	cWavDecoder::cWavDecoder(IDataSource* stream) : IAudioDecoder(stream), Valid(false)
	{
		char header[12];
		if (!Stream->seek(0, false) || Stream->read(header, 12) != 12 ||
			memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0)
			return;

		// RIFF chunks are padded to an even byte boundary. Metadata such as
		// LIST/INFO can appear before fmt or data and need not be 4-byte aligned.
		const int length = Stream->getSize();
		bool haveFormat = false;
		while (Stream->getCurrentPos() <= length - 8)
		{
			char id[4];
			int size = 0;
			if (Stream->read(id, 4) != 4 || Stream->read(&size, 4) != 4)
				return;
			const int offset = Stream->getCurrentPos();
			if (size < 0 || size > length - offset)
				return;

			if (memcmp(id, "fmt ", 4) == 0)
			{
				short format = 0;
				if (size < 16 || Stream->read(&format, 2) != 2 || format != 1 ||
					Stream->read(&Channels, 2) != 2 || (Channels != 1 && Channels != 2) ||
					Stream->read(&SampleRate, 4) != 4 || SampleRate <= 0 ||
					Stream->read(&ByteRate, 4) != 4 || Stream->read(&BlockAlign, 2) != 2 ||
					Stream->read(&BitsPerSample, 2) != 2 || (BitsPerSample != 8 && BitsPerSample != 16))
					return;
				haveFormat = true;
			}
			else if (haveFormat && memcmp(id, "data", 4) == 0)
			{
				DataSize = size;
				DataOffset = offset;
				Valid = size > 0;
				return;
			}

			if (size == length - offset || !Stream->seek(offset + size + (size & 1), false))
				return;
		}
	}

	cWavDecoder::~cWavDecoder()
	{
		Channels = 0;
		SampleRate = 0;
		ByteRate = 0;
		BlockAlign = 0;
		BitsPerSample = 0;
		DataSize = 0;
		DataOffset = 0;
		Valid = false;
	}

	AudioFormats cWavDecoder::getFormat()
	{
		if (Channels == 1 && BitsPerSample == 8)
			return EAF_8BIT_MONO;
		else if (Channels == 1 && BitsPerSample == 16)
			return EAF_16BIT_MONO;
		else if (Channels == 2 && BitsPerSample == 8)
			return EAF_8BIT_STEREO;
		else
			return EAF_16BIT_STEREO;
	}

	int cWavDecoder::getFrequency()
	{
		return SampleRate;
	}

	bool cWavDecoder::isSeekingSupported()
	{
		return true;
	}

	bool cWavDecoder::isValid()
	{
		return Valid;
	}

	int cWavDecoder::readAudioData(void* output, int amount)
	{
		int currentPos = Stream->getCurrentPos();
		int startPos = DataOffset;
		int endPos = DataOffset + DataSize;
		int amountToRead = amount;

		//Bounds checks (and adjustments if possible)
		if (currentPos > endPos)
			return 0;

		if (currentPos < startPos)
		{
			Stream->seek(startPos, false);
			currentPos = Stream->getCurrentPos();
		}

		if ((currentPos + amountToRead) > endPos)
			amountToRead = endPos - currentPos;

		if (amountToRead < 0)
			amountToRead = 0;

		return Stream->read(output, amountToRead);

	}

	bool cWavDecoder::setPosition(int position, bool relative)
	{
		int currentPos = Stream->getCurrentPos();
		int startPos = DataOffset;
		int endPos = DataOffset + DataSize;

		//Bounds checks (and adjustments if possible)
		if (!relative && position < startPos)
			position = startPos;
		if (!relative && position > endPos)
			position = endPos;
		if (relative && currentPos + position < startPos)
			position = startPos - currentPos;
		if (relative && currentPos + position > startPos)
			position = endPos - currentPos;

		Stream->seek(position, relative);
		return true;
	}

	bool cWavDecoder::seek(float seconds, bool relative)
	{
		const int bytesPerFrame = Channels * (BitsPerSample / 8);
		const int currentFrame = relative ? (Stream->getCurrentPos() - DataOffset) / bytesPerFrame : 0;
		const double target = currentFrame + double(seconds) * SampleRate;
		const int lastFrame = (std::min)(DataSize, Stream->getSize() - DataOffset) / bytesPerFrame;
		const int frame = static_cast<int>((std::max)(0.0, (std::min)(target, double(lastFrame))));
		return setPosition(DataOffset + frame * bytesPerFrame, false);
	}

	float cWavDecoder::getTotalTime()
	{
		return (float)DataSize / ((float)SampleRate * (float)Channels * (float)(BitsPerSample / 8));
	}

	int cWavDecoder::getTotalSize()
	{
		return DataSize;
	}

	int cWavDecoder::getCompressedSize()
	{
		return Stream->getSize();
	}

	float cWavDecoder::getCurrentTime()
	{
		return (float)(Stream->getCurrentPos() - DataOffset) / ((float)SampleRate * (float)Channels * (float)(BitsPerSample / 8));
	}

	int cWavDecoder::getCurrentPosition()
	{
		return Stream->getCurrentPos();
	}

	int cWavDecoder::getCurrentCompressedPosition()
	{
		return Stream->getCurrentPos();
	}

	cAudioString cWavDecoder::getType() const
	{
		return cAudioString(_CTEXT("cWavDecoder"));
	}
};

#endif


