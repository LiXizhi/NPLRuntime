#pragma once
#include <cstdint>
namespace ParaEngine
{
	class IRenderWindow
	{
	public:
		IRenderWindow() = default;
		virtual ~IRenderWindow() = default;
	public:
		virtual unsigned int GetWidth() const = 0;
		virtual unsigned int GetHeight() const = 0;
        virtual float GetScaleX() const = 0;
        virtual float GetScaleY() const = 0;
		virtual intptr_t GetNativeHandle() const = 0;

		virtual void DeleteInterface() { delete this; };
		virtual bool GetMonitorSize(int& width, int& height) const { return false; }
	};
}
