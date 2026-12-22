"""Exercise the VirGL host/guest input path on an offline disposable snapshot."""
import argparse
import base64
import gzip
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

from build_overlay import Initramfs, SOURCE


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def run(name, disk, image):
    require(disk.suffix == '.qcow2' and disk.is_file() and image.is_file(), 'Use a powered-off QCOW2 backup')
    out = Path(name + '.cpio.gz')
    require(not any(Path('.').glob(name + '.*')), 'Choose a new run name')
    compiler = Path(os.environ['SystemRoot']) / 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
    test_host = Path(name + '.exe')
    subprocess.run([str(compiler), '/nologo', '/codepage:65001', '/optimize+', '/target:winexe',
                    '/reference:System.Drawing.dll', '/reference:System.Windows.Forms.dll',
                    '/out:' + test_host.name, str(SOURCE / 'ParacraftVM.cs'), str(SOURCE / 'test_input.cs')],
                   check=True)
    overlay = Initramfs()
    script = (SOURCE / 'client.sh').read_text(encoding='utf8')
    script = script.replace('player.py linuxframestats=true', 'player.py --qa linuxframestats=true')
    script = script.replace('watcher=$!', 'watcher=$!\n/usr/bin/python3 -I /app/input_probe.py &')
    require('--qa ' in script and '/app/input_probe.py' in script, 'Unexpected client entry point')
    overlay.add('app/client.sh', script.encode())
    overlay.add('app/input_probe.py', (SOURCE / 'input_probe.py').read_bytes())
    shutil.copyfile(image, out)
    with gzip.open(out, 'ab', compresslevel=1) as stream:
        overlay.append_to(stream)
    launcher = (SOURCE / 'Start-Paracraft-Kylin-V10.cmd').read_text(encoding='ascii')
    line, = [s for s in launcher.splitlines() if s.startswith('start ')]
    args = shlex.split(line)[3:]
    args[args.index('-name') + 1] = 'Paracraft-AutoChecks-' + name
    args[args.index('-serial') + 1] = f'file:{name}.log'
    args[args.index('-initrd') + 1] = out.name
    args[args.index('-netdev') + 1] = 'user,id=wan,ipv6=off,restrict=on'
    args[args.index('-drive') + 1] = f'if=none,id=home,file={disk.name},format=qcow2,snapshot=on'
    args[-1] += ' paracraft.world=Kylin18Workshop'
    subprocess.run([str(test_host.resolve()), *args], check=True)


def verify(name):
    log = Path(name + '.log').read_text(encoding='utf8', errors='replace')
    checks = Path(name + '-checks.txt').read_text(encoding='utf8')
    require('HOST_CHECKS_OK' in checks and 'FAIL' not in checks and 'TIMEOUT' not in checks, 'Host errors')
    require(checks.count('SWITCH_OK held=0 buttons=0') == 5, 'Incomplete focus cycles')
    for token in ('KEYBOARD_EVDEV_READY', 'VM_POWER_KEY 124', 'CLIENT_READY', 'VM_CLOSE_REQUEST',
                  'CLIENT_EXIT=0', 'VM_RESULT=0', 'w=32 h=32 xhot=3 yhot=4', 'adapter=virgl'):
        require(token in log, 'Missing guest marker ' + token)
    rows = [json.loads(line[9:]) for line in log.splitlines()
            if line.startswith('QA_STATE {') and '"movement"' in line]
    require(rows and 'Kylin18Workshop' in rows[-1]['world'], 'Workshop not loaded')
    for key, targets in [('mod', [[True] * 3, [False] * 3]), ('mode', ['editor', 'game', 'editor']),
                         ('cursor', [[830, 470], [910, 440]]), ('shiftY', [0, 0.03, 0])]:
        observed = iter(r[key] for r in rows)
        for target in targets:
            require(target in observed, f'No {key} transition to {target}')
    require(not any(rows[-1]['mod']) and rows[0]['cam'] != rows[-1]['cam'], 'Stuck modifier or no camera turn')
    events = [r['action'] for r in rows]
    for key in ('esc', 'stop+ctrl+shift', 'find+ctrl', 'mode+ctrl'):
        require(any(a.get('last') == key for a in events), 'Missing BaseContext event ' + key)
    for cmd in ('/stop', '/menu window.find'):
        require(any(a.get('action') == cmd for a in events), 'Missing command ' + cmd)
    move = [r['movement'] for r in rows]
    for axis in (0, 2):
        peak = max(range(len(move)), key=lambda i: move[i][axis])
        require(move[peak][axis] > move[0][axis]+1 and
                min(p[axis] for p in move[peak:]) < move[peak][axis]-1, 'Missing WASD motion')
    require(max(p[1] for p in move) - min(p[1] for p in move) > .4, 'Did not jump')
    for label in ('game', 'menu', 'find'):
        match = re.search(r'QA_FRAME ' + label + r' ([a-zA-Z0-9+/=]+) END_FRAME', log)
        require(match, 'No screenshot for ' + label)
        photo = base64.b64decode(match.group(1), validate=True)
        require(photo.startswith(b'\xff\xd8') and photo.endswith(b'\xff\xd9'), 'Invalid JPEG')
        Path(name + '-' + label + '.jpg').write_bytes(photo)
    print('PASS', name, '5 focus cycles, WASD, jump, menu, find, stop, mode, camera, pointer, power')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('name', help='New run name or the prefix of an existing log pair')
    parser.add_argument('--disk', type=Path)
    parser.add_argument('--image', type=Path)
    parser.add_argument('--verify-only', action='store_true')
    options = parser.parse_args()
    if not re.fullmatch('[A-Za-z0-9_-]+', options.name):
        parser.error('Use a simple run name')
    if not options.verify_only:
        if not options.disk or not options.image or options.disk.parent != Path('.') or ',' in options.disk.name:
            parser.error('Specify --image and a local --disk filename')
        run(options.name, options.disk, options.image)
    verify(options.name)
