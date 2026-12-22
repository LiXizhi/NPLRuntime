"""Build Paracraft 530 ARM64 packages for openKylin or Kylin V10.

Works on the Windows cross-build host and on Linux. Run on a trusted release
archive, never on a live profile. No maintainer scripts or network access.
"""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import tarfile
import tempfile
import zipfile

APP = 'paracraft-530'
DATA = APP + '-resources'
SOURCE = Path(__file__).resolve().parent
BOOST_COMPONENTS = 'atomic chrono date-time filesystem iostreams locale log regex serialization thread'.split()
TARGETS = {
    'openkylin': ('openKylin 2.0 SP1', '1.74.0', '3', '62', 'libwebkit2gtk-4.1-0'),
    'kylin-v10': ('银河麒麟桌面 V10 SP1', '1.71.0', '1.1', '8', 'libwebkit2gtk-4.0-37'),
}
OPENKYLIN_DEPS = [
    'libc6 (>= 2.38)', 'libstdc++6 (>= 12)', 'libgcc-s1', 'zlib1g', 'libjpeg62-turbo',
    'libcurl4', 'libssl3t64', 'libglib2.0-0', 'libsdl2-2.0-0', 'libfontconfig1',
    'libgl1', 'libopenal1', 'python3 (>= 3.9)',
]
V10_DEPS = [
    'libc6 (>= 2.31)', 'libstdc++6 (>= 10)', 'libgcc-s1', 'zlib1g', 'libjpeg-turbo8',
    'libcurl4', 'libssl1.1', 'libglib2.0-0', 'libsdl2-2.0-0', 'libfontconfig1',
    'libgl1', 'libopenal1', 'python3 (>= 3.8)', 'libbz2-1.0', 'libpng16-16',
]
TOP = {'config', 'Mod', 'npl_mod', 'npl_packages', 'packages', 'script', 'worlds',
       '_emptyworld', 'character', 'Texture', 'ParaCraftSDL2', 'assets_manifest.txt',
       'main_mobile_res.pkg', 'main_530.pkg', 'paraengine.sig'}
ROOT_FILES = {'ParaCraftSDL2', 'assets_manifest.txt', 'main_mobile_res.pkg',
              'main_530.pkg', 'paraengine.sig'}
SKIP = {'run-530.sh', 'README.md', 'AudioPlaybackTest', 'FramePacingTest',
        'test_webgl_vertex_attrib_cache', 'LinuxDesktopTest'}
DESKTOP = b"""[Desktop Entry]
Type=Application
Name=Paracraft 530
Exec=paracraft-530
Terminal=false
Categories=Education;Game;
"""


def read_archive(archive):
    client, resources, checks = {}, {}, {}
    manifest = None
    with tarfile.open(archive, 'r|gz') as package:
        for item in package:
            root, _, name = item.name.partition('/')
            path = PurePosixPath(name)
            if (root != 'Paracraft-openKylin-arm64' or not item.isfile() or not name
                    or path.is_absolute() or '..' in path.parts or str(path) != name
                    or any(c in name for c in '\r\n\\') or name in checks):
                raise ValueError(f'Unsafe or duplicate archive entry {item.name!r}')
            content = package.extractfile(item).read()
            if name == 'SHA256SUMS':
                if manifest is not None:
                    raise ValueError('Multiple manifests')
                manifest = content
                continue
            checks[name] = hashlib.sha256(content).hexdigest()
            if name in SKIP:
                continue
            if re.fullmatch(r'temp/cache/[0-9a-f]/[0-9a-f]{32}[0-9]+', name):
                resources['usr/share/' + APP + '/' + name] = content
            elif name in ROOT_FILES or (len(path.parts) > 1 and path.parts[0] in TOP - ROOT_FILES):
                client['usr/lib/' + APP + '/' + name] = content
            else:
                raise ValueError(f'Unexpected profile or cache file {name!r}')
    expected = ''.join(f'{digest}  {name}\n' for name, digest in sorted(checks.items()))
    if not resources or expected.encode() != manifest or TOP - {k.split('/')[0] for k in checks}:
        raise ValueError('Incomplete package or failed checksum')
    check_binary(client['usr/lib/' + APP + '/ParaCraftSDL2'])
    return client, resources


def check_binary(binary):
    if binary[:6] != b'\x7fELF\x02\x01' or binary[18:20] != b'\xb7\x00':
        raise ValueError('Expected a Linux ARM64 executable')


def control_dependencies(target, binary, resource_version):
    # The portable base can supply the common assets, but the engine has
    # to be linked against the distribution's own libraries. Check SONAMEs
    # before publishing. The real dynamic loader is tested in each guest.
    check_binary(binary)
    _, boost, ssl, jpeg, webkit = TARGETS[target]
    for soname in (f'libboost_thread.so.{boost}', f'libssl.so.{ssl}', f'libjpeg.so.{jpeg}'):
        if soname.encode('ascii') + b'\0' not in binary:
            raise ValueError(f'Expected {soname} for {target}. Pass a matching --binary.')
    base = V10_DEPS if target == 'kylin-v10' else OPENKYLIN_DEPS
    deps = [f'{DATA} (= {resource_version})', *base]
    deps.extend('libboost-' + component + boost for component in BOOST_COMPONENTS)
    return ('Depends: ' + ', '.join(deps) + '\n'
            f'Recommends: fonts-droid-fallback, fonts-dejavu-core, {webkit}, bluez\n')


def update_client(client, binary, npl_root, scripts):
    # An engine or NPL hotfix can reuse a verified portable base. Never
    # recursively import a developer checkout or include a local profile.
    if binary:
        content = binary.read_bytes()
        check_binary(content)
        client[f'usr/lib/{APP}/ParaCraftSDL2'] = content
    if bool(npl_root) != bool(scripts):
        raise ValueError('--npl-root and --script must be supplied together')
    for name in scripts:
        path = PurePosixPath(name)
        if (not path.parts or path.parts[0] not in ('script', 'Mod', 'npl_mod', 'npl_packages')
                or str(path) != name or path.suffix != '.lua' or any(c in name for c in '\r\n\\:')
                or any(part.startswith('.') for part in path.parts)):
            raise ValueError(f'Expected a relative NPL script path, got {name!r}')
        source = (npl_root / path).resolve(strict=True)
        source.relative_to(npl_root.resolve())
        client[f'usr/lib/{APP}/{name}'] = source.read_bytes()


def prepare_public_client(client):
    """Remove internal tools and sample credentials from the 530 staging tree."""
    omit = (
        'script/apps/Aries/ParacraftCI/', 'script/apps/Aries/Debug/GMCmd_Server.lua',
        'script/apps/Aries/Creator/Game/Tasks/EasyBuilder/Copilot/test/',
        'script/apps/Aries/Creator/HttpAPI/test/', 'script/apps/GameServer/test/',
        'script/kids/3DMapSystemApp/API/test/', 'script/test/TestCurl.lua',
        'script/test/TestJabber.lua', 'script/test/TestNPL.lua',
        'script/apps/GameServer/LobbyService/GSL_LobbyMatchMaker.lua',
        'script/apps/WebServer/admin/wp-content/pages/wiki/auth/github.page',
        'script/apps/Aries/Partners/qvod/server_api.lua', 'script/ide/System/UI/Vue/Example/Image.html',
        'script/kids/3DMapSystemApp/Assets/AssetManifestPage.lua',
        'script/kids/3DMapSystemApp/Assets/AssetManifestPage_cmdline.lua',
        'script/kids/3DMapSystemApp/Assets/coreManifestPage.lua',
    )
    # Restrict edits to reviewed legacy examples and embedded accounts. Keep
    # variable references, user-entered data and unrelated NPL source intact.
    accounts = {
        'Mod/GeneralGameServerMod/Server/MySql/MySql.lua',
        'Mod/WorldShare/database/SessionsData.lua',
        'npl_packages/ParacraftBuildinMod/Mod/CodePku/database/SessionsData.lua',
        'script/apps/Aquarius/main_loop.lua', 'script/apps/Aries/main_loop.lua',
        'script/apps/Aries/main_loop_noUI.lua', 'script/apps/Aries/Login/MainLogin_noUI.lua',
        'script/apps/Aries/Login/LocalUserSelectPage.lua',
        'script/apps/Aries/Combat/Battlefield/BattlefieldClient.lua',
        'script/apps/Aries/Creator/Game/Emscripten/EmscriptenMQTT.lua',
        'script/apps/Aries/Creator/Game/KeepWorkMall/MallSaveUtil.lua',
        'script/apps/Aries/Partners/PartnerUserAPI.lua', 'script/apps/Aries/SlashCommand/cmd_system.lua',
        'script/apps/GameServer/rest_webservice_wrapper.lua', 'script/apps/NPLRouter/NPLRouter.lua',
        'script/ide/System/os/GetUrl.lua', 'script/ide/test/test_commonlib.lua',
        'script/kids/3DMapSystemApp/API/webservice_wrapper.lua',
        'script/kids/3DMapSystemItem/PowerItemManager.lua', 'script/kids/3DMapSystemNetwork/JGSL_doc.txt',
    }
    password = re.compile(rb'''(?i)(\b(?:_?password|passwd|CURLOPT_PROXYUSERPWD)\s*=\s*)(["'])[^"'\r\n]*\2''')
    sample_url = re.compile(rb'''(?i)([?&](?:access_token|token)=)[\w.+/=-]{16,}''')
    sensitive = re.compile(
        rb'-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----[\r\n\\]|eyJhbGciOi[\w=-]{15,}\.'
        rb'|(?:ftp|https?)://[^/\s:@]+:[^/\s@]+@'
        rb'''|(?i:\b(?:api[_-]?key|kw_key|secret[_-]?key|access[_-]?token|client[_-]?secret|app[_-]?secret)'''
        rb'''["']?\s*[:=]\s*["'][a-zA-Z0-9_+/=-]{16,}["'])''')
    root = f'usr/lib/{APP}/'
    for key in list(client):
        name = key[len(root):]
        if any(name.startswith(item) if item.endswith('/') else name == item for item in omit):
            del client[key]
            continue
        path = PurePosixPath(name)
        if path.suffix.lower() in {'.pem', '.key', '.pfx', '.p12', '.ppk', '.log', '.db', '.sqlite'} or path.name.lower() in {
                'qiniu.yaml', '.env', 'id_rsa', 'cookies.txt'}:
            raise ValueError(f'Unexpected private file in public package: {name}')
        if path.suffix.lower() not in {'.lua', '.html', '.htm', '.page', '.npl', '.xml', '.js', '.json',
                                       '.py', '.sh', '.ps1', '.md', '.txt', '.ini', '.cfg', '.yaml', '.yml'}:
            continue
        body = client[key]
        if name in accounts:
            body = password.sub(rb'\1\2\2', body)
        if name in {'script/ide/System/Encoding/rsa.lua', 'script/ide/System/Encoding/jwt.lua',
                    'script/ide/System/os/network/SocketIO/SocketIOClient.lua'}:
            # Only strip lines inside the opening documentation block.
            header, end, code = body.partition(b']]')
            if end and b'--[[' in header:
                header = b''.join(line for line in header.splitlines(keepends=True)
                                  if b'PRIVATE KEY-----' not in line and b'eyJhbGciOi' not in line)
                body = header + end + code
        if b'token=' in body.lower():
            body = sample_url.sub(rb'\1', body)
        if sensitive.search(body):
            raise ValueError(f'Review embedded credential in {name}')
        client[key] = body


def v10_window_defaults(client):
    # Only change the portable preview's original small window. Leave a
    # custom resolution or a fullscreen configuration intact.
    key = f'usr/lib/{APP}/config/config.txt'
    config = client.get(key, b'')
    defaults = {b'ScreenWidth = 640': b'ScreenWidth = 1280',
                b'ScreenHeight = 360': b'ScreenHeight = 720'}
    if {b'StartFullscreen = false', *defaults} <= set(config.splitlines()):
        lines = config.splitlines(keepends=True)
        for i, line in enumerate(lines):
            text = line.rstrip(b'\r\n')
            if text in defaults:
                lines[i] = defaults[text] + line[len(text):]
        client[key] = b''.join(lines)


def publish_local(stage, output):
    files = list(stage.iterdir())
    for path in files:
        dst = output / path.name
        if dst.is_symlink() or (dst.exists() and hashlib.sha256(dst.read_bytes()).digest()
                                != hashlib.sha256(path.read_bytes()).digest()):
            raise ValueError(f'Changed content for {path.name}. Increase its package version.')
    for path in files:
        if not (output / path.name).exists():
            path.rename(output / path.name)


def tar_gz(files):
    stream = io.BytesIO()
    with gzip.GzipFile(fileobj=stream, mode='wb', mtime=0, compresslevel=5) as gz:
        with tarfile.open(fileobj=gz, mode='w|', format=tarfile.GNU_FORMAT) as tar:
            folders = {p for name in files for p in PurePosixPath(name).parents if p.parts}
            for directory in sorted(folders):
                info = tarfile.TarInfo('./' + str(directory) + '/')
                info.type, info.mode = tarfile.DIRTYPE, 0o755
                tar.addfile(info)
            for name, content in sorted(files.items()):
                info = tarfile.TarInfo('./' + name)
                info.size = len(content)
                if name in ('usr/bin/' + APP, 'usr/lib/' + APP + '/ParaCraftSDL2', 'usr/sbin/' + APP + '-update'):
                    info.mode = 0o755
                tar.addfile(info, io.BytesIO(content))
    return stream.getvalue()


def write_deb(target, name, version, arch, files, extra, description, maintainer):
    size = sum((len(data) + 1023) // 1024 for data in files.values())
    control = (f'Package: {name}\nVersion: {version}\nArchitecture: {arch}\n'
               f'Maintainer: {maintainer}\nSection: education\nPriority: optional\n'
               f'Installed-Size: {size}\n{extra}Description: {description}\n')
    sums = ''.join(f'{hashlib.md5(b, usedforsecurity=False).hexdigest()}  {n}\n'
                   for n, b in sorted(files.items()))
    filename = target / f'{name}_{version}_{arch}.deb'
    # Debian binary package format 2.0 uses a three-member ar archive.
    with filename.open('wb') as out:
        out.write(b'!<arch>\n')
        for member, body in [('debian-binary', b'2.0\n'),
                             ('control.tar.gz', tar_gz({'control': control.encode(), 'md5sums': sums.encode()})),
                             ('data.tar.gz', tar_gz(files))]:
            out.write(f'{member:<16}{0:<12}{0:<6}{0:<6}{"100644":<8}{len(body):<10}`\n'.encode())
            out.write(body)
            if len(body) % 2:
                out.write(b'\n')
    checksum_file(filename)
    return filename


def checksum_file(filename):
    digest = hashlib.sha256(filename.read_bytes()).hexdigest()
    summary = f'{digest}  {filename.name}\n'
    filename.with_name(filename.name + '.sha256').write_bytes(summary.encode())
    print(summary, end='', flush=True)


def write_bundle(client, resources, target='openkylin'):
    # Use only the two files produced in this build. An existing output
    # directory may contain older builds, signing material and other data.
    output = client.with_suffix('.zip')
    install = f"""Paracraft 530 预览版 · {TARGETS[target][0]} ARM64

请先通过可信渠道核对 ZIP 的 SHA-256。退出客户端，备份已有作品，再在解压后的目录打开终端。
首次安装需要两个包，系统依赖由麒麟软件源或内网镜像提供。依次运行以下命令。

sha256sum -c ./*.deb.sha256
sudo apt install ./{resources.name} ./{client.name}
paracraft-530 --version
paracraft-530

请以普通用户启动，也可以在桌面菜单打开 Paracraft 530。
本版进入本地 530 示例世界。默认用户数据保存在 ~/.local/share/paracraft-530。
若配置了 XDG_DATA_HOME，数据保存在其下的 paracraft-530 目录。
使用 X11 桌面和支持 OpenGL 的显卡驱动。进入世界后点击窗口，按 W、A、S、D 移动，
按住鼠标右键拖动转动视角，按空格跳跃。先等场景加载完成，再测试移动和转镜。
若启动失败，请检查终端输出、用户数据目录下的 log.txt 和显卡驱动。

已有系统版可以直接执行上面的安装命令升级，无需卸载或覆盖用户目录。
若已安装相同版本的资源包，只需升级客户端。

sudo apt install ./{client.name}

离线安装不会注册自动更新源。签名软件源部署、回退与性能复测见 README.md。
"""
    def add(archive, name, contents):
        entry = zipfile.ZipInfo(f'{target}-530/' + name)
        entry.create_system = 3
        entry.external_attr = 0o100644 << 16
        archive.writestr(entry, contents)

    with zipfile.ZipFile(output, 'w') as archive:
        for package in (client, resources):
            add(archive, package.name, package.read_bytes())
            sums = package.with_suffix('.deb.sha256')
            add(archive, sums.name, sums.read_bytes())
        for name in ('README.md', 'frame_report.py'):
            add(archive, name, (SOURCE / name).read_bytes().replace(b'\r\n', b'\n'))
        add(archive, 'INSTALL.txt', install.encode('utf-8'))
    checksum_file(output)
    return output


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('archive', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('--version', required=True)
    cli.add_argument('--resource-version', required=True)
    cli.add_argument('--target', choices=TARGETS, default='openkylin')
    cli.add_argument('--bundle', action='store_true', help='also build a versioned offline ZIP and checksum')
    cli.add_argument('--public', action='store_true', help='exclude internal 530 tools and sample credentials')
    cli.add_argument('--binary', type=Path, help='replacement ARM64 ParaCraftSDL2 executable')
    cli.add_argument('--npl-root', type=Path, help='root of a trusted NPL checkout')
    cli.add_argument('--script', action='append', default=[], help='one NPL path relative to --npl-root')
    cli.add_argument('--maintainer', default='Paracraft local build <root@localhost>')
    args = cli.parse_args()
    for version in (args.version, args.resource_version):
        if not re.fullmatch(r'[0-9][0-9a-zA-Z.+~]*(-[0-9a-zA-Z.+~]+)?', version):
            cli.error('Expected a Debian upstream version with optional revision')
    if '\n' in args.maintainer or '\r' in args.maintainer:
        cli.error('Invalid maintainer')
    client, resources = read_archive(args.archive)
    update_client(client, args.binary, args.npl_root, args.script)
    if args.public:
        prepare_public_client(client)
    if args.target == 'kylin-v10':
        v10_window_defaults(client)
        # Distribute the updater without trusting any channel or enabling
        # a timer. The administrator supplies a repository and its public key.
        client['usr/sbin/' + APP + '-update'] = (SOURCE / 'paracraft-530-update.py').read_bytes().replace(b'\r\n', b'\n')
        for extension in ('service', 'timer'):
            unit = APP + '-update.' + extension
            client['lib/systemd/system/' + unit] = (SOURCE / unit).read_bytes().replace(b'\r\n', b'\n')
    client['usr/bin/' + APP] = (SOURCE / 'paracraft-530.py').read_bytes().replace(b'\r\n', b'\n')
    client['usr/share/applications/' + APP + '.desktop'] = DESKTOP
    client['usr/lib/' + APP + '/release.json'] = json.dumps(
        dict(version=args.version, resources=args.resource_version)).encode()
    args.output.mkdir(parents=True, exist_ok=True)
    extra = control_dependencies(args.target, client[f'usr/lib/{APP}/ParaCraftSDL2'], args.resource_version)
    system = 'Kylin V10' if args.target == 'kylin-v10' else 'openKylin'
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        stage = Path(tmp)
        data_deb = write_deb(stage, DATA, args.resource_version, 'all', resources, '',
                             'Public asset cache for the Paracraft 530 test world', args.maintainer)
        app_deb = write_deb(stage, APP, args.version, 'arm64', client, extra,
                            f'Paracraft desktop client and NPL scripts for {system} ARM64 (530 preview)', args.maintainer)
        if args.bundle:
            write_bundle(app_deb, data_deb, args.target)
        publish_local(stage, args.output)


if __name__ == '__main__':
    main()
