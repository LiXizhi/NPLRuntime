"""Start the installed package under the nonprivileged test account."""
import os
from pathlib import Path
import re
import sys

os.setgroups([])
os.setgid(1000)
os.setuid(1000)
os.environ.update(HOME='/home/player', USER='player', LOGNAME='player',
                  XDG_RUNTIME_DIR='/home/player/run', PYTHONDONTWRITEBYTECODE='1')
os.environ.pop('DBUS_SESSION_BUS_ADDRESS', None)
os.chdir('/home/player')
args = list(sys.argv[1:])
# The demo disk can reopen a named local world. Never treat boot parameters
# as arbitrary client flags, paths or URLs. Fall back to the bundled 530.
for option in Path('/proc/cmdline').read_text().split():
    match = re.fullmatch(r'paracraft\.world=([A-Za-z0-9_-]{1,100})', option)
    if match:
        world = 'worlds/DesignHouse/' + match[1] + '/'
        if (Path('.local/share/paracraft-530') / world / 'tag.xml').is_file():
            args.append('world=' + world)
        break
os.execv('/usr/bin/paracraft-530', ['paracraft-530', *args])
