#pragma once
#include <sys/inotify.h>

namespace ParaEngine
{
	inline int OpenDirectoryMonitor()
	{
		return ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	}

	inline int WatchDirectory(int fd, const char* path, bool explicitRoot = false)
	{
		// The directory can disappear or become a symlink after enumeration.
		// Preserve explicitly requested roots, including symlinked workspaces.
		return ::inotify_add_watch(fd, path, IN_ONLYDIR | (explicitRoot ? 0 : IN_DONT_FOLLOW) |
			IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_FROM | IN_MOVED_TO |
			IN_DELETE_SELF | IN_MOVE_SELF);
	}
}
