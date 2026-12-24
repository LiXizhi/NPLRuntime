"""Tests for the 530 system package, using only temporary data."""
import hashlib
import io
from pathlib import Path
import runpy
import sys
import tarfile
import tempfile
import unittest
import zipfile
from unittest.mock import patch

import build_debs as build
import frame_report


class PackageTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def archive(self, extra=None, *, corrupt=False):
        entries = {p if p in build.ROOT_FILES else p + '/file': b'test' for p in build.TOP}
        entries['ParaCraftSDL2'] = b'\x7fELF\x02\x01' + bytes(12) + b'\xb7\x00'
        entries['temp/cache/a/' + 'a' * 32 + '1'] = b'x'
        entries.update(extra or {})
        entries['SHA256SUMS'] = ''.join(f'{hashlib.sha256(b).hexdigest()}  {n}\n'
                                         for n, b in sorted(entries.items())).encode()
        if corrupt:
            entries['script/file'] = b'modified'
        path = self.root / 'package.tar.gz'
        with tarfile.open(path, 'w:gz') as out:
            for name, body in entries.items():
                item = tarfile.TarInfo('Paracraft-openKylin-arm64/' + name)
                item.size = len(body)
                out.addfile(item, io.BytesIO(body))
        return path

    def test_desktop_second_launch(self):
        # Argument preparation is independent of Linux's profile lock.
        with patch.dict(sys.modules, fcntl=object()):
            desktop_args = runpy.run_path(str(build.SOURCE / 'paracraft-530.py'))['desktop_args']
        defaults = desktop_args([])
        forwarded = ['--forward-args', 'singleinstance=true']
        self.assertEqual(defaults, ['world=lixizhi_world_CodeBlockTest'] + forwarded)
        for name in ('测试 世界.p3d', './测试 1,2;3=4.p3d'):
            self.assertEqual(desktop_args([name]), forwarded + ['world=' + str(Path(name).absolute())])
        args = ['multipleinstance=true', 'world=worlds/测试 1', 'paracraft://cmd/loadworld 530']
        self.assertEqual(desktop_args(args), forwarded + args)
        self.assertEqual(desktop_args(['paracraft://cmd/loadworld/530']), forwarded + ['paracraft://cmd/loadworld/530'])
        with self.assertRaises(SystemExit):
            desktop_args(['bad"name.p3d'])
        with self.assertRaises(SystemExit):
            desktop_args(['world="unfinished.p3d'])

    def test_cache_and_profile_separation(self):
        client, resources = build.read_archive(self.archive({'run-530.sh': b'excluded'}))
        self.assertEqual(len(resources), 1)
        self.assertFalse(any('/temp/' in name or 'run-530.sh' in name for name in client))
        for name in ['temp/cache/bad', 'config/../test', 'database/user.db', '/tmp/token', 'ParaCraftSDL2/child']:
            with self.subTest(name=name), self.assertRaises(ValueError):
                build.read_archive(self.archive({name: b'private'}))
        with self.assertRaises(ValueError):
            build.read_archive(self.archive(corrupt=True))

    def test_public_preview(self):
        root = 'usr/lib/paracraft-530/'
        main = root + 'script/apps/Aries/main_loop.lua'
        demo = root + 'script/ide/System/os/network/SocketIO/SocketIOClient.lua'
        other = root + 'script/normal.lua'
        client = {
            main: b'-- password="sample"\r\nlocal password = input\r\n',
            demo: b'--[[\nlocal token = "eyJhbGciOi_example"\n]]\nreturn SocketIOClient',
            other: b'local k = "password"\nreturn k',
            root + 'script/apps/Aries/ParacraftCI/internal.lua': b'private',
            root + 'Mod/ui.html': b'?id=1&token=sample_sample_sample&v=2',
        }
        build.prepare_public_client(client)
        self.assertEqual(len(client), 4)
        self.assertEqual(client[main], b'-- password=""\r\nlocal password = input\r\n')
        self.assertEqual(client[demo], b'--[[\n]]\nreturn SocketIOClient')
        self.assertEqual(client[other], b'local k = "password"\nreturn k')
        self.assertEqual(client[root + 'Mod/ui.html'], b'?id=1&token=&v=2')
        for name, data in [('config/.env', b'x'), ('script/user.key', b'x'),
                           ('script/sample.page', b'-- access_token = "example_example_example"'),
                           ('script/new.lua', b'ftp://user:sample@server')]:
            with self.subTest(name=name), self.assertRaises(ValueError):
                build.prepare_public_client({root + name: data})

    def test_target_dependencies(self):
        client, _ = build.read_archive(self.archive())
        elf = client['usr/lib/paracraft-530/ParaCraftSDL2']
        old = elf + b'\0libboost_thread.so.1.71.0\0libssl.so.1.1\0libjpeg.so.8\0'
        new = elf + b'\0libboost_thread.so.1.74.0\0libssl.so.3\0libjpeg.so.62\0'
        control = build.control_dependencies('kylin-v10', old, '530.1')
        for pkg in ('libc6 (>= 2.31)', 'libjpeg-turbo8', 'libssl1.1', 'libboost-thread1.71.0',
                    'libwebkit2gtk-4.0-37', 'python3 (>= 3.8)', 'paracraft-530-resources (= 530.1)'):
            self.assertIn(pkg, control)
        self.assertNotIn('libssl3', control)
        self.assertIn('libssl3t64', build.control_dependencies('openkylin', new, '530.1'))
        for target, wrong in [('kylin-v10', new), ('openkylin', old), ('kylin-v10', elf)]:
            with self.subTest(target=target), self.assertRaises(ValueError):
                build.control_dependencies(target, wrong, '530.1')

    def test_v10_preview_window(self):
        key = 'usr/lib/paracraft-530/config/config.txt'
        small = b'StartFullscreen = false\r\nScreenWidth = 640\r\nScreenHeight = 360\r\n'
        client = {key: small}
        build.v10_window_defaults(client)
        self.assertEqual(client[key], small.replace(b'640', b'1280').replace(b'360', b'720'))
        for custom in (small.replace(b'false', b'true'), small.replace(b'640', b'800')):
            client[key] = custom
            build.v10_window_defaults(client)
            self.assertEqual(client[key], custom)

    def test_explicit_npl_update(self):
        client, _ = build.read_archive(self.archive())
        (self.root / 'script').mkdir()
        name = 'script/main.lua'
        (self.root / name).write_bytes(b'return true')
        build.update_client(client, None, self.root, [name])
        self.assertEqual(client['usr/lib/paracraft-530/' + name], b'return true')
        for bad in ('script/../main.lua', 'config/user.lua', 'script/.git/main.lua', 'script/user.db'):
            with self.assertRaises(ValueError):
                build.update_client(client, None, self.root, [bad])
        with self.assertRaises(ValueError):
            build.update_client(client, self.root / name, None, [])

    def test_reject_reused_version(self):
        stage = self.root / 'stage'
        stage.mkdir()
        (self.root / 'v1.deb').write_bytes(b'original')
        (stage / 'v1.deb').write_bytes(b'changed')
        (stage / 'data.deb').write_bytes(b'new')
        with self.assertRaises(ValueError):
            build.publish_local(stage, self.root)
        self.assertEqual((self.root / 'v1.deb').read_bytes(), b'original')
        self.assertFalse((self.root / 'data.deb').exists())

    def test_offline_bundle(self):
        client = self.root / 'paracraft-530_0.5.30~n1.4_arm64.deb'
        data = self.root / 'paracraft-530-resources_530.2_all.deb'
        (self.root / 'previous.deb').write_bytes(b'old')
        for package in (client, data):
            package.write_bytes(package.stem.encode())
            build.checksum_file(package)
        path = build.write_bundle(client, data)
        expected = hashlib.sha256(path.read_bytes()).hexdigest()
        self.assertEqual(path.with_suffix('.zip.sha256').read_text().split()[0], expected)
        with zipfile.ZipFile(path) as archive:
            self.assertIsNone(archive.testzip())
            self.assertEqual(len(archive.namelist()), 7)
            install = archive.read('openkylin-530/INSTALL.txt').decode()
            for package in (client, data):
                self.assertIn('./' + package.name, install)
                name = 'openkylin-530/' + package.name
                self.assertEqual(archive.read(name), package.read_bytes())
                self.assertEqual(archive.read(name + '.sha256').decode().split()[0],
                                 hashlib.sha256(package.read_bytes()).hexdigest())
            self.assertFalse(any('previous.deb' in name for name in archive.namelist()))
        self.assertEqual(hashlib.sha256(build.write_bundle(client, data).read_bytes()).hexdigest(), expected)
        with zipfile.ZipFile(build.write_bundle(client, data, 'kylin-v10')) as archive:
            self.assertIn('V10 SP1', archive.read('kylin-v10-530/INSTALL.txt').decode())

    def test_frame_report(self):
        log = self.root / 'log.txt'
        log.write_text(
            'options|actual render dist is set to 48\n'
            'LinuxFrameStats frames=120 fps=30.0 medianMs=33 p95Ms=36 over40Ms=2\n'
            'LinuxFrameStages mean/peakMs nplMain=2.0/12.0 scene3D=10/20\n'
            'LinuxPresent slow=3 workOver30=2 waitLate4=2 swapOver8=1 slowMeanMs=33.20/4.20/6.50\n'
            'LinuxPresent slow=0 workOver30=2 waitLate4=0 swapOver8=0\n'
            'LinuxFrameStats frames=120 fps=20.0 medianMs=50 p95Ms=65 over40Ms=98\n'
            'LinuxPresent slow=98 workOver30=88 waitLate4=6 swapOver8=15\n'
            'LinuxFrameStages mean/peakMs nplMain=4/24 scene3D=12/30\n')
        report, _ = frame_report.read_log(log)
        self.assertEqual(report['meanFPS'], 24)
        self.assertEqual(report['loggedDistances'], [48])
        self.assertEqual(report['stageMs']['nplMain']['medianPeak'], 18)
        self.assertEqual(report['over40Ms'], 100)
        self.assertEqual(report['presentation'], dict(windows=2, slow=101, workOver30=90,
                                                      waitLate4=8, swapOver8=16))
        last, _ = frame_report.read_log(log, last=1)
        self.assertEqual(last['presentation']['waitLate4'], 6)
        self.assertEqual(last['p95MsRange'], [65, 65])
        with self.assertRaises(ValueError):
            frame_report.read_log(log, last=3)

    def test_update_source_and_plan(self):
        # The APT parser is also tested on cross-build systems without fcntl.
        with patch.dict(sys.modules, {'fcntl': object()}):
            ctx = runpy.run_path(str(build.SOURCE / 'paracraft-530-update.py'))
        key = '/etc/paracraft-530/updates/channel.gpg'
        source = ctx['source_entry']
        for url in ('https://example.com/v10/', 'file:/srv/qa'):
            self.assertEqual(source(url, key), f'deb [arch=arm64 signed-by={key}] {url.rstrip("/")}/ ./\n')
        for bad in ('http://example.com', 'file:relative', 'file://host/path', 'https://user@host/',
                    'https://example.com/ [trusted=yes]', 'https://example.com/\ndeb file:/tmp ./'):
            with self.assertRaises(ValueError):
                source(bad, key)
        plan = ctx['validate_plan']
        self.assertEqual(plan('Inst paracraft-530:arm64 [1] (2 local)\nConf paracraft-530 (2 local)'),
                         ['paracraft-530'])
        self.assertFalse(plan('0 upgraded, 0 newly installed.'))
        for bad in ('Remv paracraft-530', 'Inst unrelated', 'Conf unrelated'):
            with self.assertRaises(ValueError):
                plan(bad)

    def test_offline_snapshot_is_exact_and_local_only(self):
        with patch.dict(sys.modules, {'fcntl': object()}):
            ctx = runpy.run_path(str(build.SOURCE / 'paracraft-530-update.py'))
        release = self.root / 'test_InRelease'
        pin = self.root / 'snapshot.sha256'
        local = 'file:/app/repo'
        self.assertIsNone(ctx['snapshot_pin'](local, self.root))
        with self.assertRaises(ValueError):
            ctx['verify_release'](self.root, None)
        release.write_bytes(b'signed offline metadata')
        digest = hashlib.sha256(release.read_bytes()).hexdigest()
        pin.write_text(digest)
        self.assertIsNone(ctx['snapshot_pin']('https://example.com', self.root))
        with patch.dict(ctx['snapshot_pin'].__globals__, check_permissions=lambda p: None):
            self.assertEqual(ctx['snapshot_pin'](local, self.root), digest)
            pin.write_text('not a digest')
            with self.assertRaises(ValueError):
                ctx['snapshot_pin'](local, self.root)
        ctx['verify_release'](self.root, digest)
        release.write_bytes(b'another signed version')
        with self.assertRaises(ValueError):
            ctx['verify_release'](self.root, digest)

    @unittest.skipIf(sys.platform == 'win32', 'Requires Linux file locks and symlinks')
    def test_upgrade_keeps_user_data(self):
        app = self.root / 'app'
        resources = self.root / 'resources'
        profile = self.root / 'user'
        for path in (app / 'config', app / 'worlds', app / 'Mod/Builtin',
                     app / 'script', resources / 'temp/cache/a', profile):
            path.mkdir(parents=True)
        for f in ('config/default', 'config/user', 'worlds/demo', 'script/main.lua'):
            (app / f).write_bytes(b'v1')
        (resources / 'temp/cache/a/id').write_bytes(b'cache')
        ctx = runpy.run_path(str(build.SOURCE / 'paracraft-530.py'))
        setup = ctx['setup']
        setup.__globals__.update(APP=app, RESOURCES=resources)
        setup(profile, dict(version='1', resources='1'))
        for f in ('config/user', 'worlds/demo', 'Mod/mine', 'temp/cache/a/id'):
            (profile / f).write_bytes(b'mine')
        for f in ('config/default', 'config/user', 'worlds/demo', 'script/main.lua'):
            (app / f).write_bytes(b'v2')
        (resources / 'temp/cache/a/new').write_bytes(b'new')
        for _ in range(2):
            setup(profile, dict(version='2', resources='2'))
        for f in ('config/user', 'worlds/demo', 'Mod/mine', 'temp/cache/a/id'):
            self.assertEqual((profile / f).read_bytes(), b'mine')
        for f in ('config/default', 'script/main.lua'):
            self.assertEqual((profile / f).read_bytes(), b'v2')
        self.assertEqual((profile / 'temp/cache/a/new').read_bytes(), b'new')
        self.assertTrue((profile / 'Mod/Builtin').is_symlink())


if __name__ == '__main__':
    unittest.main()
