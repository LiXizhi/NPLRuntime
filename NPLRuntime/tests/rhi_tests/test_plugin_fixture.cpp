// The minimal NPL plugin only exports LibActivate. Older plugins can also
// describe themselves without supplying the optional LibInit entry point.
extern "C" __declspec(dllexport) int LibActivate(int type, void*)
{
	return type + 1;
}

#if !defined(PLUGIN_activation)
extern "C" __declspec(dllexport) const char* LibDescription()
{
	return "fixture";
}

extern "C" __declspec(dllexport) int LibNumberClasses()
{
#if defined(PLUGIN_incomplete)
	return 1; // LibClassDesc is deliberately absent.
#else
	return 0;
#endif
}
#endif
