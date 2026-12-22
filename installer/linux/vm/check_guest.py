"""Exercise the isolated QEMU guest, never the host pointer or an existing VM.

Run in the VM staging directory, using a disposable copy of pc530-home.raw.
'first' intentionally adds test data to a previously clean profile.
"""
import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import time

SOURCE = Path(__file__).resolve().parent


def arguments(mode):
    cmd = (SOURCE / 'Start-Paracraft-Kylin-V10.cmd').read_text(encoding='ascii')
    line, = [s for s in cmd.splitlines() if s.startswith('start ')]
    args = shlex.split(line)[3:]
    args[args.index('-display') + 1] = 'none'
    pos = args.index('-monitor')
    args[pos:pos + 2] = ['-qmp', 'stdio']
    pos = args.index('-device') + 1
    args[pos] = 'virtio-gpu-pci,xres=1280,yres=800,max_outputs=1'
    args[args.index('-serial') + 1] = f'file:live-{mode}.log'
    args[-1] = args[-1].replace('paracraft=play', 'paracraft=' + mode)
    return [str(Path('qemu/qemu-system-aarch64.exe').resolve()), *args]


def absolute(x, y):
    return [dict(type='abs', data=dict(axis=axis, value=round((v + 0.5) * 32767 / extent)))
            for axis, v, extent in [('x', x, 1280), ('y', y, 800)]]


def qmp(proc, command, **args):
    proc.stdin.write((json.dumps(dict(execute=command, arguments=args)) + '\n').encode())
    proc.stdin.flush()
    while True:
        resp = json.loads(proc.stdout.readline())
        if 'error' in resp:
            raise RuntimeError(resp['error'])
        if 'return' in resp:
            return resp['return']


def check_game(proc, mode, log):
    mouse, = qmp(proc, 'query-mice')
    if not (mouse['current'] and mouse['absolute']):
        raise RuntimeError('The guest must use one absolute pointing device')
    print('Input device', mouse['name'], flush=True)
    actions = set()
    deadline = time.monotonic() + 800
    while proc.poll() is None and time.monotonic() < deadline:
        data = log.read_text(encoding='utf-8', errors='replace') if log.exists() else ''
        if 'IN_WORLD' in data and 'focus' not in actions:
            qmp(proc, 'input-send-event', events=absolute(830, 510))
            actions.add('focus')
        if 'DRAG_READY' in data and 'drag' not in actions:
            for down in (True, False):
                qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='right', down=down))])
                if down:
                    for n in range(1, 11):
                        time.sleep(0.14)
                        qmp(proc, 'input-send-event', events=absolute(830 + 8 * n, 510 - 3 * n))
            actions.add('drag')
        if 'CLIENT_READY' in data and 'frame' not in actions:
            qmp(proc, 'screendump', filename=f'live-{mode}.png', format='png')
            actions.add('frame')
        if 'VM_RESULT=' in data:
            break
        time.sleep(0.2)
    proc.wait(timeout=50)
    if len(actions) != 3:
        raise RuntimeError('Incomplete in-game input test')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('first', 'setupdates', 'upgrade', 'recheck'))
    mode = parser.parse_args().mode
    log = Path(f'live-{mode}.log')
    with open(f'live-{mode}.err', 'w') as err:
        proc = subprocess.Popen(arguments(mode), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=err, creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            if 'QMP' not in json.loads(proc.stdout.readline()):
                raise RuntimeError('Cannot connect to the QEMU monitor')
            qmp(proc, 'qmp_capabilities')
            if mode in ('first', 'recheck'):
                check_game(proc, mode, log)
            else:
                # Never interrupt dpkg while installing or updating the virtual disk.
                proc.wait()
        finally:
            if proc.poll() is None and mode in ('first', 'recheck'):
                qmp(proc, 'quit')
    data = log.read_text(encoding='utf-8', errors='replace')
    expected = ['VM_RESULT=0', 'PERSISTENCE_MOUNTED', 'PRESERVED ']
    if mode in ('first', 'recheck'):
        expected.extend(['FOCUS_STABLE_OK', 'KEYBOARD_RECOVERY_OK', 'x=830 y=510', 'x=910 y=480',
                         'CLIENT_EXIT=0', 'WorldCommon.OpenWorld', 'LinuxFrameStats frames=', 'CLIENT_READY'])
    if mode == 'first':
        expected.extend(['CHECK_BASE_OK', 'CHECK_RESOURCES_OK', '0.5.30~n1.6.kylin10'])
    elif mode == 'setupdates':
        expected.extend(['BADSIG', 'TAMPER_REJECTED', 'QA_CHANNEL_CONFIGURED'])
    elif mode == 'upgrade':
        expected.extend(['AUTO_UPGRADE_INSTALLED', 'AUTO_CHECK_OK', '0.5.30~n1.8.kylin10'])
    elif mode == 'recheck':
        expected.extend(['0.5.30~n1.8.kylin10', 'AUTO_CHECK_OK', 'up to date', 'DEFER_OK'])
    missing = [key for key in expected if key not in data]
    if missing or proc.returncode != 0 or 'FAILED ' in data:
        raise RuntimeError(f'Check {log}: return code {proc.returncode}, missing {missing}')
    print(mode, 'passed', re.findall('PRESERVED [0-9]+ files [0-9a-f]+', data))


if __name__ == '__main__':
    main()
