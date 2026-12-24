#pragma once
//-----------------------------------------------------------------------------
// Class:	Header only utility functions 
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine Co.
// Date:	2010.4.21
// Desc: Some util functions that can be used in plugins without the need to link with the core library. 
//-----------------------------------------------------------------------------
#include "PEtypes.h"

#ifdef _WIN32
#include <time.h>
#else
// linux implementation
#include <sys/time.h>
#include <unistd.h>
#endif 

namespace ParaEngine
{
	/**
	* Main class. 
	*/
	class CParaUtils
	{
	public:
		static int64 GetTimeMS()
		{
			return (GetTimeUS()/1000);
		}

		/** Get time in microseconds. */
		static int64 GetTimeUS()
		{
#ifdef _WIN32
			// QPC is synchronized across processors on supported Windows systems.
			// Reading the clock must not move the caller or reset its affinity.
			static const int64 frequency = []() {
				LARGE_INTEGER value;
				QueryPerformanceFrequency(&value);
				return value.QuadPart;
			}();
			LARGE_INTEGER counter;
			QueryPerformanceCounter(&counter);
			const int64 seconds = counter.QuadPart / frequency;
			const int64 remainder = counter.QuadPart % frequency;
			return seconds * 1000000 + remainder * 1000000 / frequency;
#else
			static bool initialized=false;
			static timeval tp;
			static int64 initialTime;

			// Linux implementation
			if ( initialized == false)
			{
				gettimeofday( &tp, 0 );
				initialized=true;
				// I do this because otherwise RakNetTime in milliseconds won't work as it will underflow when dividing by 1000 to do the conversion
				initialTime = ( tp.tv_sec ) * (int64) 1000000 + ( tp.tv_usec );
			}

			// GCC
			int64 curTime;
			gettimeofday( &tp, 0 );

			curTime = ( tp.tv_sec ) * (int64) 1000000 + ( tp.tv_usec );
			// Subtract from initialTime so the millisecond conversion does not underflow
			return curTime - initialTime;
#endif
		}
	};
}
