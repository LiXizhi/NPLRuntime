"""Run with python3 tests/linux/test_server_lifecycle.py [path/to/ParaEngineServer]."""

import argparse
import ctypes
import os
from pathlib import Path
import re
import resource
import signal
import socket
import subprocess
import tempfile
import time


def children():
    return [int(pid) for pid in Path("/proc/thread-self/children").read_text().split()]


def block_stop_signals():
    # Simulate a service manager with a non-default signal mask.
    signal.pthread_sigmask(signal.SIG_BLOCK, (signal.SIGINT, signal.SIGTERM))
    signal.signal(signal.SIGINT, signal.SIG_IGN)


def limit_descriptors():
    # The loader can open one file, but the startup pipe needs two descriptors.
    resource.setrlimit(resource.RLIMIT_NOFILE, (4, 4))


def wait_connected(pid, address, peer=None):
    deadline = time.monotonic() + 20
    while peer is None:
        try:
            peer = socket.create_connection(address, timeout=1)
        except ConnectionRefusedError:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"{pid} did not listen on {address}")
            time.sleep(0.05)

    # A TCP handshake alone can succeed while accept() is still pending.
    with peer:
        local = "0100007F:%04X" % address[1]
        remote = "0100007F:%04X" % peer.getsockname()[1]
        while time.monotonic() < deadline:
            fds = set()
            for fd in Path(f"/proc/{pid}/fd").iterdir():
                try:
                    fds.add(os.readlink(fd))
                except FileNotFoundError:
                    pass
            for row in Path("/proc/net/tcp").read_text().splitlines()[1:]:
                fields = row.split()
                if fields[1:4] == [local, remote, "01"] and f"socket:[{fields[9]}]" in fds:
                    return
            time.sleep(0.05)
    raise RuntimeError(f"{pid} did not accept {remote}")


def check_backoff(pid, folder, address):
    # Only constrain this child. Keep the connection queued until accept()
    # has reached its retry cap, then verify the very same peer is admitted.
    log = Path(folder) / "log.txt"
    expected = [10, 20, 40, 80, 160, 320, 640, 1000, 1000]
    original = resource.prlimit(pid, resource.RLIMIT_NOFILE)
    with socket.socket() as peer:
        peer.settimeout(2)
        resource.prlimit(pid, resource.RLIMIT_NOFILE, (3, original[1]))
        try:
            peer.connect(address)
            deadline = time.monotonic() + 10
            while True:
                delays = [int(ms) for ms in re.findall(rb"retry in (\d+) ms", log.read_bytes())]
                if len(delays) >= len(expected) or time.monotonic() >= deadline:
                    break
                time.sleep(0.05)
            if delays[:len(expected)] != expected:
                raise RuntimeError(f"unexpected accept backoff {delays[:12]}")
        finally:
            resource.prlimit(pid, resource.RLIMIT_NOFILE, original)
        wait_connected(pid, address, peer)
        print("PASS accept backoff and queued peer recovery", flush=True)


def run_case(command, folder, address, mode, stop):
    read_fd, write_fd = os.pipe()
    with os.fdopen(write_fd, "wb") as writer:
        writer.write(b"\n")
    with os.fdopen(read_fd, "rb") as reader:
        proc = subprocess.Popen(command + [mode], cwd=folder, stdin=reader,
                                preexec_fn=block_stop_signals)
        try:
            pid = proc.pid
            if mode == "-d":
                if proc.wait(timeout=20) != 0:
                    raise RuntimeError("daemon launcher failed")
                pid, = children()
                if os.getsid(pid) != pid or any(
                        os.readlink(f"/proc/{pid}/fd/{fd}") != "/dev/null" for fd in range(3)):
                    raise RuntimeError("daemon did not detach")
            wait_connected(pid, address)
            if stop == signal.SIGTERM:
                check_backoff(pid, folder, address)
            wait_connected(pid, address)
            os.kill(pid, stop)
            if mode == "-d":
                deadline = time.monotonic() + 10
                while True:
                    done, status = os.waitpid(pid, os.WNOHANG)
                    if done:
                        break
                    if time.monotonic() >= deadline:
                        raise RuntimeError("daemon ignored stop signal")
                    time.sleep(0.05)
            else:
                status = proc.wait(timeout=10)
            if status != 0 or reader.read() != b"\n":
                raise RuntimeError(f"{mode} failed clean stop or consumed stdin, status={status}")
            print(f"PASS {mode} {stop.name} pid={pid} port={address[1]}", flush=True)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path, nargs="?", default=Path("build-server/bin/ParaEngineServer"))
    server = parser.parse_args().server.resolve(strict=True)
    # Adopt the detached child so we can check its status and clean it up on failure.
    PR_SET_CHILD_SUBREAPER = 36
    if ctypes.CDLL(None).prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0 or children():
        raise RuntimeError("run as a standalone Linux process with child subreaper support")
    with tempfile.TemporaryDirectory(prefix="npl-server-") as tmp:
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            address = sock.getsockname()
        script = Path(tmp) / "server test.lua"
        script.write_text(f'NPL.StartNetServer("127.0.0.1", "{address[1]}");\n', encoding="utf8")
        command = [str(server), f"writablepath={tmp}/", f"bootstrapper={script}"]
        try:
            failure = subprocess.run(command + ["-d"], cwd=tmp, preexec_fn=limit_descriptors, timeout=10)
            if failure.returncode != 1 or children():
                raise RuntimeError(f"expected daemon setup failure, got {failure.returncode}")
            for mode, stop in [("-D", signal.SIGTERM), ("-d", signal.SIGINT), ("-D", signal.SIGINT)]:
                run_case(command, tmp, address, mode, stop)
        finally:
            for pid in children():
                os.kill(pid, signal.SIGKILL)
                os.waitpid(pid, 0)


if __name__ == "__main__":
    main()
