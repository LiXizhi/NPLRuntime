#pragma once
#ifdef _WIN32
// Keep Windows headers out of MuJoCoSimulation.cpp (std::byte / RPC byte).
namespace ParaScripting
{
	class RobotRuntimeLibrary
	{
	public:
		using Symbol = void (*)();
		RobotRuntimeLibrary(const char* module, bool requiresAvx);
		~RobotRuntimeLibrary();
		RobotRuntimeLibrary(const RobotRuntimeLibrary&) = delete;
		RobotRuntimeLibrary& operator=(const RobotRuntimeLibrary&) = delete;
		Symbol Require(const char* name) const;
		// Successfully bound APIs back objects that may outlive global teardown.
		void KeepLoaded() { handle = nullptr; }
	private:
		void* handle = nullptr;
	};
}
#endif
