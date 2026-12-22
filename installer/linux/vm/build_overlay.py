"""Append the test guest to a trusted minimal V10 ARM64 initramfs.

Run in the VM staging directory. Never copy a home directory, private key,
or extra files from the APT working tree into this image.
"""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import shutil
import tarfile
import tempfile
import time

SOURCE = Path(__file__).resolve().parent
EXTRAS = ('linux-modules-5.4.18-35-generic', 'linux-modules-extra-5.4.18-35-generic',
          'e2fsprogs', 'libext2fs2', 'libss2', 'curl', 'xinput', 'openssl')


class Initramfs:
    """Minimal newc writer for regular files, directories and symlinks."""
    def __init__(self):
        self.data = bytearray()
        self.seen = set()

    def add(self, name, contents=b'', mode=0o100644):
        path = PurePosixPath(name)
        if not path.parts or path.is_absolute() or '..' in path.parts or str(path) != name:
            raise ValueError(f'Bad guest path {name}')
        if name in self.seen:
            return
        if '/' in name:
            self.add(str(path.parent), mode=0o40755)
        self.seen.add(name)
        key = name.encode() + b'\0'
        fields = (len(self.seen), mode, 0, 0, 1, 1700000000, len(contents), 0, 0, 0, 0, len(key), 0)
        self.data += b'070701' + ''.join(f'{i:08x}' for i in fields).encode() + key
        self.data += bytes(-len(self.data) % 4)
        self.data += contents
        self.data += bytes(-len(self.data) % 4)

    def append_to(self, stream):
        self.add('TRAILER!!!')
        self.data += bytes(-len(self.data) % 512)
        stream.write(self.data)


def data_member(package, checksum):
    data = Path('v10-debs', package + '.deb').read_bytes()
    if hashlib.sha256(data).hexdigest() != checksum or data[:8] != b'!<arch>\n':
        raise ValueError(f'Unverified V10 package {package}')
    cursor = 8
    while cursor + 60 <= len(data):
        header = data[cursor:cursor + 60]
        size = int(header[48:58])
        cursor += 60
        if header.startswith(b'data.tar.'):
            return tarfile.open(fileobj=io.BytesIO(data[cursor:cursor + size]), mode='r:*')
        cursor += size + size % 2
    raise ValueError(f'No data member in {package}')


def add_system_files(image):
    index = json.loads(Path('v10-metadata.json').read_bytes())
    for package in EXTRAS:
        with data_member(package, index[package]['SHA256']) as archive:
            for member in archive:
                name = str(PurePosixPath(member.name))
                if package.startswith('linux-modules-'):
                    name = PurePosixPath(name).name
                    if name not in ('rtc-pl031.ko', 'overlay.ko'):
                        continue
                elif not name.startswith(('lib/', 'usr/lib/', 'usr/bin/', 'sbin/', 'etc/')):
                    continue
                if member.issym():
                    image.add(name, member.linkname.encode(), 0o120777)
                elif member.isfile() or member.islnk():
                    image.add(name, archive.extractfile(member).read(), 0o100000 | member.mode)
    for folder in ('misc', 'file'):
        image.add(f'usr/share/{folder}/magic.mgc', b'../../lib/file/magic.mgc', 0o120777)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ca-bundle', required=True, type=Path)
    parser.add_argument('--output', type=Path, default=Path('pc530-kylin-v10.cpio.gz'))
    parser.add_argument('--test-channel', action='store_true', help='embed the offline n1.8 QA repository')
    parser.add_argument('--channel-key-sha256', help='independently verified public key SHA-256')
    args = parser.parse_args()
    if args.output.exists() or args.output.suffixes[-2:] != ['.cpio', '.gz']:
        parser.error('Choose a new .cpio.gz file')
    image = Initramfs()
    add_system_files(image)
    bundle = args.ca_bundle.read_bytes()
    if b'BEGIN CERTIFICATE' not in bundle or b'PRIVATE KEY' in bundle:
        raise ValueError('Expected public CA certificates only')
    image.add('etc/ssl/certs/ca-certificates.crt', bundle)
    for name in ('init.sh', 'actions.sh', 'client.sh', 'next.sh', 'update.sh',
                 'xorg.conf', 'player.py', 'preserve.py', 'mouse.py', 'keyboard.py'):
        data = (SOURCE / name).read_text(encoding='utf-8').encode()
        if name == 'init.sh':
            image.add('init', data.replace(b'BUILDTIME', str(int(time.time())).encode()), 0o100755)
        else:
            image.add('app/' + name, data)
    for binary in ('focus', 'xptr'):
        path = Path('v10focus' if binary == 'focus' else binary)
        image.add('app/' + binary, path.read_bytes(), 0o100755)
    if args.test_channel:
        key = Path('channel-2036.gpg').read_bytes()
        # Require a separately authenticated public-key digest, never one
        # fetched from the repository whose signatures it will verify.
        if not args.channel_key_sha256 or hashlib.sha256(key).hexdigest() != args.channel_key_sha256.lower():
            parser.error('Verify and pin the local VM public key with --channel-key-sha256')
        if not key or key[0] not in (0x98, 0x99, 0x9a, 0xc6):
            parser.error('Expected a binary OpenPGP public-key export')
        image.add('app/channel.gpg', key)
        repo = Path('update-lab18')
        snapshot = hashlib.sha256((repo / 'InRelease').read_bytes()).hexdigest()
        image.add('app/snapshot.sha256', (snapshot + '\n').encode())
        updater = (SOURCE.parent / 'paracraft-530-update.py').read_bytes().replace(b'\r\n', b'\n')
        image.add('app/updater.py', updater, 0o100755)
        # The resource package is unchanged and already present after the CDN install.
        for name in ('InRelease', 'Packages', 'Packages.gz', 'corrupt/InRelease',
                     'paracraft-530_0.5.30~n1.8.kylin10_arm64.deb'):
            image.add('app/repo/' + name, (repo / name).read_bytes())
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        stage = Path(tmp) / args.output.name
        shutil.copyfile('v10-base.cpio.gz', stage)
        with gzip.open(stage, 'ab', compresslevel=1) as target:
            image.append_to(target)
        stage.rename(args.output)
    print(args.output, args.output.stat().st_size)


if __name__ == '__main__':
    main()
