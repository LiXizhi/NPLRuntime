#!/usr/bin/python3 -I
"""Launch the system client with a private, writable NPL working directory."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

APP = Path('/usr/lib/paracraft-530')
RESOURCES = Path('/usr/share/paracraft-530')
PROFILE = 'paracraft-530'


def install_file(source, target):
    # Interrupted initialization can safely resume. Never follow an existing
    # symlink when replacing a default file.
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as tmp:
        try:
            with source.open('rb') as stream:
                shutil.copyfileobj(stream, tmp)
            tmp.close()
            os.replace(tmp.name, target)
        finally:
            Path(tmp.name).unlink(missing_ok=True)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def setup(root, release):
    marker = root / '.installed.json'
    previous = json.loads(marker.read_text()) if marker.is_file() else {}
    if previous.get('release') == release:
        return
    old_defaults = previous.get('defaults', {})
    defaults = {}
    # Keep the required engine layout. The package manager replaces code at
    # these stable paths. User-created mods live beside the built-in links.
    for src in APP.iterdir():
        if src.name in ('release.json', 'config', 'worlds'):
            continue
        if src.name in ('Mod', 'npl_mod'):
            (root / src.name).mkdir(exist_ok=True)
            entries = src.iterdir()
        else:
            entries = (src,)
        for entry in entries:
            target = root / entry.relative_to(APP)
            if target.is_symlink() and os.readlink(target) == str(entry):
                continue
            if target.is_symlink() or target.exists():
                sys.exit(f'Existing user file conflicts with packaged content: {target}')
            target.symlink_to(entry)

    for folder in ('config', 'worlds'):
        for source in (APP / folder).rglob('*'):
            if not source.is_file():
                continue
            key = str(source.relative_to(APP))
            target = root / key
            target.parent.mkdir(parents=True, exist_ok=True)
            if folder == 'config':
                defaults[key] = digest(source)
            if target.is_symlink():
                continue
            if not target.exists() or (key in old_defaults and target.is_file()
                                       and defaults.get(key) != old_defaults[key]
                                       and digest(target) == old_defaults[key]):
                install_file(source, target)

    # Only seed missing public cache entries. An engine-only update leaves
    # the user's downloaded resources and world data untouched.
    if previous.get('release', {}).get('resources') != release['resources']:
        for source in (RESOURCES / 'temp/cache').glob('*/*'):
            target = root / source.relative_to(RESOURCES)
            if not target.exists() and not target.is_symlink():
                target.parent.mkdir(parents=True, exist_ok=True)
                install_file(source, target)
    with tempfile.NamedTemporaryFile('w', dir=root, delete=False) as tmp:
        json.dump(dict(release=release, defaults=defaults), tmp)
    os.replace(tmp.name, marker)


def desktop_args(args):
    # Resolve a file association before switching to the writable profile.
    # Keep world=worlds/... relative to the profile, as on a cold start.
    # Keep the sample world and other package defaults out of the IPC payload.
    result = ['--forward-args', 'singleinstance=true']
    for arg in args:
        if (arg.lower().endswith('.p3d') and '://' not in arg and
                ('=' not in arg or '/' in arg.partition('=')[0])):
            arg = 'world=' + os.path.abspath(arg)
        if arg.startswith('world=') and '"' in arg:
            value = arg[6:]
            if not (value.startswith('"') and value.endswith('"') and value.count('"') == 2):
                sys.exit('A world path cannot contain double quotes.')
        result.append(arg)
    if not any(arg.startswith(('world=', 'paracraft://')) for arg in result):
        result.insert(0, 'world=lixizhi_world_CodeBlockTest')
    return result


def main():
    args = sys.argv[1:]
    # Share the system directory lock with the updater across all desktop
    # users. Keep the descriptor open across exec for the lifetime of SDL.
    app_fd = os.open(APP, os.O_DIRECTORY | os.O_RDONLY)
    try:
        fcntl.flock(app_fd, fcntl.LOCK_SH | fcntl.LOCK_NB)
    except BlockingIOError:
        sys.exit('Paracraft is updating. Please start it again after the update.')
    os.set_inheritable(app_fd, True)
    release = json.loads((APP / 'release.json').read_text())
    if args == ['--version']:
        print('paracraft-530', release['version'], 'resources', release['resources'])
        return
    if os.geteuid() == 0:
        sys.exit('Run paracraft-530 as a regular desktop user.')
    os.umask(0o077)
    data = Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local/share')
    if not data.is_absolute():
        data = Path.home() / '.local/share'
    root = data / PROFILE
    root.mkdir(parents=True, exist_ok=True)
    with (root / '.setup.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        setup(root, release)
        for folder in ('database', 'temp', 'worlds', 'Mod'):
            (root / folder).mkdir(exist_ok=True)
    if args[:1] == ['--qa']:
        args[:1] = ['debug=main', 'paracraft_qa_port=8099']
    args = desktop_args(args)
    os.chdir(root)
    os.execv('./ParaCraftSDL2', ['./ParaCraftSDL2', '--renderer=opengl', f'dev={root}',
             'mc=true', 'isDevEnv=true', 'lang=zhCN', 'noupdate=true', 'noclientupdate=true',
             'httpdebug=false', 'bootstrapper=script/apps/Aries/main_loop.lua',
             'waitforcommandline=true', *args])


if __name__ == '__main__':
    main()
