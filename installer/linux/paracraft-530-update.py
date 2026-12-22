#!/usr/bin/python3 -I
"""Opt-in signed APT updates for the Kylin V10 ARM64 530 preview."""
import fcntl
import hashlib
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

APP = Path('/usr/lib/paracraft-530')
CONFIG = Path('/etc/paracraft-530/updates')
PACKAGES = ('paracraft-530', 'paracraft-530-resources')


def check_permissions(path, directory=False):
    info = path.lstat()
    expected = stat.S_ISDIR if directory else stat.S_ISREG
    if not expected(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o022:
        raise ValueError(f'Expected an administrator-owned path without group or public write access: {path}')


def source_entry(uri, key):
    # The two configuration files contain a single URL and a binary public
    # keyring. Never accept raw APT directives or trusted=yes from a channel.
    if not re.fullmatch(r'[A-Za-z0-9:/._~-]+', uri):
        raise ValueError('Invalid repository URL')
    parts = urlsplit(uri)
    if (parts.scheme == 'https' and parts.hostname and parts.port in (None, 443)
            or parts.scheme == 'file' and not parts.netloc and parts.path.startswith('/')):
        return f'deb [arch=arm64 signed-by={key}] {uri.rstrip("/")}/ ./\n'
    raise ValueError('Use HTTPS or an absolute file: repository')


def validate_plan(output):
    changes = []
    for line in output.splitlines():
        if line.startswith(('Inst ', 'Conf ', 'Remv ', 'Purg ')):
            action, name = line.split()[:2]
            name = name.split(':')[0]
            if action not in ('Inst', 'Conf') or name not in PACKAGES:
                raise ValueError('Update would modify unrelated packages or remove a package')
            if action == 'Inst':
                changes.append(name)
    return changes


def snapshot_pin(uri, config):
    """Only an administrator-pinned, offline InRelease may outlive one week."""
    path = config / 'snapshot.sha256'
    if not uri.startswith('file:') or not path.exists():
        return None
    check_permissions(path)
    pin = path.read_text(encoding='ascii').strip()
    if not re.fullmatch('[0-9a-f]{64}', pin):
        raise ValueError('Invalid offline snapshot digest')
    return pin


def verify_release(lists, pin):
    entries = list(lists.glob('*InRelease'))
    if len(entries) != 1:
        raise ValueError('Expected one fresh signed InRelease')
    if pin and hashlib.sha256(entries[0].read_bytes()).hexdigest() != pin:
        raise ValueError('Unexpected offline snapshot')


def client_active():
    # n1.6 predates the shared lock. Also cover clients started before the
    # first updater-enabled package was installed.
    for entry in Path('/proc').glob('[0-9]*/exe'):
        try:
            exe = os.readlink(entry)
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            continue
        if exe in (str(APP / 'ParaCraftSDL2'), str(APP / 'ParaCraftSDL2') + ' (deleted)'):
            return True
    return False


def upgrade():
    if os.geteuid() != 0:
        raise ValueError('Run the updater as the system administrator')
    if not (CONFIG / 'source').exists():
        print('Updates disabled. No channel is configured.')
        return
    for directory in (CONFIG.parent, CONFIG):
        check_permissions(directory, True)
    key = CONFIG / 'channel.gpg'
    for path in (key, CONFIG / 'source'):
        check_permissions(path)
    uri = (CONFIG / 'source').read_text().strip()
    source = source_entry(uri, key)
    pin = snapshot_pin(uri, CONFIG)
    # APT still verifies signatures, Date and the signed Valid-Until field.
    max_age = 3650 * 86400 if pin else 7 * 86400
    if client_active():
        print('Update deferred. A client is running.')
        return
    # Never read system repository lists or cached indexes during the check.
    # A failed download therefore cannot fall back to a stale cached release.
    with tempfile.TemporaryDirectory(prefix='pc530-', dir='/var/lib/apt') as work:
        root = Path(work)
        root.chmod(0o755)
        (root / 'channel.list').write_text(source)
        (root / 'channel.list').chmod(0o644)
        (root / 'lists').mkdir(mode=0o755)
        apt = ['/usr/bin/apt-get', '-o', f'Dir::Etc::sourcelist={root}/channel.list',
               '-o', 'Dir::Etc::sourceparts=-', '-o', f'Dir::State::lists={root}/lists',
               '-o', 'Dir::Cache::pkgcache=', '-o', 'Dir::Cache::srcpkgcache=',
               '-o', 'Acquire::AllowInsecureRepositories=false',
               '-o', 'Acquire::Check-Valid-Until=true', '-o', f'Acquire::Max-ValidTime={max_age}',
               '-o', 'Acquire::https::Timeout=30', '-o', 'Acquire::Retries=1',
               '-o', 'APT::Get::AllowUnauthenticated=false', '-o', 'APT::Get::Allow-Downgrades=false',
               '--no-install-recommends', '--no-remove', '-y']
        env = dict(os.environ, LC_ALL='C', DEBIAN_FRONTEND='noninteractive')
        subprocess.run(apt + ['update'], env=env, check=True)
        verify_release(root / 'lists', pin)
        args = ['--only-upgrade', 'install', PACKAGES[0]]
        plan = subprocess.check_output(apt + ['-s'] + args, env=env, text=True)
        changes = validate_plan(plan)
        if not changes:
            print('Paracraft 530 is up to date.')
            return
        if PACKAGES[0] not in changes:
            raise ValueError('A resource-only change must include a matching client')
        # Prepare the download before blocking new game launches.
        subprocess.run(apt + ['--download-only'] + args, env=env, check=True)
        fd = os.open(APP, os.O_DIRECTORY | os.O_RDONLY)
        try:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                print('Update deferred. A client is running.')
                return
            if client_active():
                print('Update deferred. A client is running.')
                return
            # The same authenticated package lists remain private to this run.
            subprocess.run(apt + args, env=env, check=True)
            print('Updated ' + ', '.join(changes))
        finally:
            os.close(fd)


if __name__ == '__main__':
    try:
        upgrade()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f'Update failed: {error}')
