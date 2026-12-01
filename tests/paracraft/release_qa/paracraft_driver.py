#!/usr/bin/env python3
"""Cross-platform (Windows & macOS) zero-disruption Paracraft QA driver.

Guarantees:
- Never hijacks OS mouse or keyboard (zero global SendInput / CGEvent).
- Never calls BringToFront or steals foreground focus.
- Launches an isolated background instance (SW_SHOWNOACTIVATE on Windows,
  hidden native window on macOS) and drives everything via paracraft-cli HTTP API.
- Captures screenshots silently from the engine's own framebuffer
  (`take_screenshot` / `capture_camera`) and synthesizes smooth H.264 MP4
  videos + combined chaptered montage via ffmpeg.
"""
from __future__ import annotations

import base64
from io import BytesIO
import json
import os
from pathlib import Path
import platform
import plistlib
import shutil
import socket
import subprocess
import time
from typing import Any, Callable
import urllib.error
import urllib.parse
import urllib.request
from uuid import uuid4

from PIL import Image


def is_windows() -> bool:
    return platform.system().lower() == "windows"


def is_macos() -> bool:
    return platform.system().lower() == "darwin"


def find_free_port(start: int = 18099, end: int = 18199) -> int:
    for port in range(start, end):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            if sock.connect_ex(("127.0.0.1", port)) != 0:
                return port
    raise RuntimeError("No free TCP port found in range")


def http_get_json(url: str, timeout: float = 10.0) -> dict[str, Any]:
    req = urllib.request.Request(url, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def http_post_json(url: str, payload: dict[str, Any], timeout: float = 30.0) -> dict[str, Any]:
    data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        headers={"Content-Type": "application/json; charset=utf-8"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


class ParacraftClient:
    """HTTP client for paracraft-cli with zero desktop focus disruption."""

    def __init__(self, port: int = 8099, host: str = "127.0.0.1") -> None:
        self.host = host
        self.port = port
        self.base_url = f"http://{host}:{port}/ajax/paracraft_cli"
        self._proc: subprocess.Popen[Any] | None = None
        self.world_path: str | None = None

    def health(self, timeout: float = 4.0) -> dict[str, Any] | None:
        try:
            res = http_get_json(f"{self.base_url}?action=health", timeout=timeout)
            if isinstance(res, dict) and res.get("ok"):
                return res.get("result", res)
        except Exception:
            return None
        return None

    def invoke(self, action: str, params: dict[str, Any] | None = None, timeout: float = 45.0) -> dict[str, Any]:
        res = http_post_json(self.base_url, {"action": action, "params": params or {}}, timeout=timeout)
        if not isinstance(res, dict):
            raise RuntimeError(f"Unexpected response from {action}: {res!r}")
        if not res.get("ok"):
            raise RuntimeError(f"paracraft-cli {action} failed: {res}")
        result = res.get("result")
        if isinstance(result, dict) and result.get("ok") is False:
            raise RuntimeError(f"paracraft-cli {action} error: {result.get('error') or result}")
        return result if isinstance(result, dict) else {"result": result}

    def run_npl(self, code: str, timeout: float = 45.0) -> Any:
        res = self.invoke("run_npl_code", {"code": code}, timeout=timeout)
        return res.get("result", res)

    @classmethod
    def launch_macos_qa(
        cls, scripts_dir: Path, engine_dir: Path, round_dir: Path, port: int, locale: str, renderer: str = "auto",
    ) -> "ParacraftClient":
        """Start a hidden instance and verify its process and disposable world."""
        client = cls(port)
        with socket.socket() as sock:
            if sock.connect_ex((client.host, client.port)) == 0:
                raise RuntimeError(f"Port {port} is already in use; refusing to reuse another client")
        source_app = engine_dir / "build/mac/bin/Paracraft.app"
        app = round_dir / "Paracraft QA.app"
        shutil.copytree(source_app, app, symlinks=True)
        plist_path = app / "Contents/Info.plist"
        with plist_path.open("rb") as plist_file:
            plist = plistlib.load(plist_file)
        plist["CFBundleIdentifier"] = f"io.paracraft.qa.{uuid4().hex}"
        plist["LSUIElement"] = True
        with plist_path.open("wb") as plist_file:
            plistlib.dump(plist, plist_file)
        subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", str(app)], check=True, capture_output=True)
        exe = app / "Contents/MacOS/Paracraft"
        profile = round_dir / "profile"
        profile.mkdir()
        with (round_dir / "native-console.log").open("wb") as log:
            client._proc = subprocess.Popen(
                [str(exe), f"--renderer={renderer}", f"dev={scripts_dir}", f"writablepath={profile}/",
                 "mc=true", "isDevEnv=true", f"paracraft_qa_port={port}", "noupdate=true", "noclientupdate=true",
                 "bootstrapper=script/apps/Aries/main_loop.lua"],
                cwd=round_dir,
                env={**os.environ, "PARACRAFT_QA_BACKGROUND": "1", "ALSOFT_DRIVERS": "null"},
                stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            )
        try:
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                if client._proc.poll() is not None:
                    raise RuntimeError(f"QA process exited ({client._proc.returncode})")
                health = client.health(timeout=1)
                if health and health.get("pid") == client._proc.pid and health.get("worldEntered"):
                    break
                time.sleep(1)
            else:
                raise TimeoutError(f"QA process did not enter its initial world on CLI port {port}")
            writable = client.run_npl("return ParaIO.GetWritablePath()")
            if not isinstance(writable, str) or Path(writable).resolve() != profile.resolve():
                raise RuntimeError(f"QA writable profile mismatch: {writable!r}")
            language = "enUS" if locale == "en" else "zhCN"
            client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/Common/Translation.lua");
commonlib.gettable("MyCompany.Aries.Game.Common.Translation").ChangeLanguage("{language}");
local stage = commonlib.getfield("MyCompany.Aries.Creator.Game.Tasks.Community.Login.FrontPage3DWorld");
if stage and stage.isActive then stage.Shutdown(); end
-- Shutting down the stage early bypasses its OnBeforeLoadWorld dialog cleanup.
local offline = NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/Community/Offline/CommunityOfflinePage.lua");
if offline then offline.ClosePage(); end
local login = NPL.load("(gl)Mod/WorldShare/cellar/MainLogin/MainLogin.lua");
if login then login:Close(); end
""")
            created = client.invoke("run_command", {"world": {"operation": "create", "name": "ReleaseQA"}})
            world = created["worldPath"]
            local_world = profile / world
            if not local_world.resolve().is_relative_to(profile.resolve()) or not (local_world / "tag.xml").is_file():
                raise RuntimeError(f"QA world is outside the verified profile or missing: {world!r}")
            client.open_world(path=world)
            client.wait_for_world(local_world)
            client.world_path = str(local_world.resolve())
            return client
        except BaseException:
            client.close()
            raise

    def wait_for_world(self, world: Path) -> None:
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            health = self.health(timeout=1)
            if health and health.get("worldEntered") and health.get("worldPath"):
                if Path(health["worldPath"]).resolve() == world.resolve() and self.run_npl(
                    "return GameLogic.is_started == true and not ParaScene.GetAttributeObject():GetField('BlockInput', true)"
                ) is True:
                    return
            time.sleep(1)
        raise TimeoutError("Disposable world did not finish loading")

    def close(self) -> None:
        if self._proc is None or self._proc.poll() is not None:
            return
        self._proc.terminate()
        try:
            self._proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self._proc.kill()
            self._proc.wait()

    def run_command(self, cmd: str, timeout: float = 30.0) -> dict[str, Any]:
        return self.invoke("run_command", {"command": cmd}, timeout=timeout)

    def open_world(self, path: str | None = None, project_id: int | None = None) -> dict[str, Any]:
        params: dict[str, Any] = {}
        if project_id is not None:
            params["projectId"] = project_id
        elif path:
            params["path"] = path
        return self.invoke("open_world", params, timeout=60.0)

    def get_world_info(self) -> dict[str, Any]:
        return self.invoke("world_status", {}, timeout=15.0)

    def tail_log(self, lines: int = 30) -> str:
        res = self.invoke("tail_log", {"lines": lines}, timeout=15.0)
        if isinstance(res, dict):
            return str(res.get("text") or res.get("log") or res.get("lines") or "")
        return str(res)

    def take_screenshot_bytes(
        self,
        width: int = 960,
        height: int = 540,
        use_camera: bool = False,
        camera_params: dict[str, Any] | None = None,
    ) -> bytes:
        action = "camera_capture" if use_camera else "screenshot"
        params = dict(camera_params or {})
        params.setdefault("width", width)
        params.setdefault("height", height)
        res = self.invoke(action, params, timeout=30.0)
        b64 = res.get("data") or res.get("base64") or res.get("image") or res.get("imageBase64") or ""
        if isinstance(b64, str) and "," in b64 and b64.startswith("data:"):
            b64 = b64.split(",", 1)[1]
        if not b64:
            # Fallback: check if a file path was returned
            file_path = res.get("path") or res.get("filepath")
            if file_path and Path(file_path).is_file():
                return Path(file_path).read_bytes()
            raise RuntimeError(f"{action} returned no image bytes: keys={list(res.keys())}")
        return base64.b64decode(b64)

    def save_screenshot_webp(
        self,
        out_path: Path,
        width: int = 960,
        height: int = 540,
        quality: int = 86,
        use_camera: bool = False,
        camera_params: dict[str, Any] | None = None,
    ) -> Path:
        raw = self.take_screenshot_bytes(width=width, height=height, use_camera=use_camera, camera_params=camera_params)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        with Image.open(BytesIO(raw)) as img:
            rgb = img.convert("RGB")
            rgb.save(out_path, "WEBP", quality=quality, method=4)
        return out_path

    def record_sequence_mp4(
        self,
        out_mp4: Path,
        frames: int = 16,
        fps: int = 6,
        step_interval: float = 0.22,
        step_fn: Callable[[int], None] | None = None,
        width: int = 960,
        height: int = 540,
        cover_webp: Path | None = None,
    ) -> tuple[Path, Path | None]:
        """Silently capture in-engine frames and encode to browser-playable H.264 MP4."""
        ffmpeg = shutil.which("ffmpeg")
        if not ffmpeg:
            raise RuntimeError("ffmpeg not found on PATH")
        tmp_dir = out_mp4.parent / f".frames_{out_mp4.stem}"
        if tmp_dir.exists():
            shutil.rmtree(tmp_dir, ignore_errors=True)
        tmp_dir.mkdir(parents=True, exist_ok=True)

        captured_paths: list[Path] = []
        try:
            for idx in range(frames):
                if step_fn is not None:
                    step_fn(idx)
                raw = self.take_screenshot_bytes(width=width, height=height)
                frame_file = tmp_dir / f"frame_{idx:04d}.jpg"
                with Image.open(BytesIO(raw)) as img:
                    rgb = img.convert("RGB")
                    # Ensure even dimensions for H.264 yuv420p
                    w, h = rgb.size
                    ew, eh = w - (w % 2), h - (h % 2)
                    if (ew, eh) != (w, h):
                        rgb = rgb.resize((ew, eh), Image.Resampling.LANCZOS)
                    rgb.save(frame_file, "JPEG", quality=90)
                captured_paths.append(frame_file)
                if idx + 1 < frames and step_interval > 0:
                    time.sleep(step_interval)

            if cover_webp and captured_paths:
                mid = captured_paths[len(captured_paths) // 2]
                cover_webp.parent.mkdir(parents=True, exist_ok=True)
                with Image.open(mid) as img:
                    img.convert("RGB").save(cover_webp, "WEBP", quality=86, method=4)

            out_mp4.parent.mkdir(parents=True, exist_ok=True)
            cmd = [
                ffmpeg,
                "-y",
                "-framerate", str(fps),
                "-i", str(tmp_dir / "frame_%04d.jpg"),
                "-c:v", "libx264",
                "-pix_fmt", "yuv420p",
                "-movflags", "+faststart",
                "-crf", "23",
                str(out_mp4),
            ]
            proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if proc.returncode != 0:
                raise RuntimeError(f"ffmpeg encode failed: {proc.stderr[-600:]}")
            return out_mp4, cover_webp
        finally:
            shutil.rmtree(tmp_dir, ignore_errors=True)

    @classmethod
    def ensure_running(
        cls,
        scripts_dir: Path,
        engine_dir: Path,
        port: int = 8099,
        launch_if_missing: bool = True,
        wait_seconds: float = 90.0,
    ) -> "ParacraftClient":
        """Reuse an already-healthy paracraft-cli instance or launch one silently in background."""
        client = cls(port=port)
        info = client.health(timeout=2.5)
        if info is not None:
            return client
        if not launch_if_missing:
            raise RuntimeError(f"No paracraft-cli listening on 127.0.0.1:{port}")

        if is_windows():
            exe = scripts_dir / "bin64" / "ParaEngineClient.exe"
            if not exe.is_file():
                exe = engine_dir / "build-win64" / "bin" / "ParaEngineClient.exe"
            if not exe.is_file():
                raise FileNotFoundError(f"ParaEngineClient.exe not found under {scripts_dir}/bin64 or {engine_dir}/build-win64/bin")

            # Launch with SW_SHOWNOACTIVATE (4): visible to GPU compositor so
            # TakeScreenshot renders live frames, yet NEVER steals keyboard/mouse focus!
            # IMPORTANT: pass a raw command string so Windows CRT does not backslash-escape
            # ParaEngine's key="value" arguments.
            si = subprocess.STARTUPINFO()
            si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            si.wShowWindow = 4  # SW_SHOWNOACTIVATE
            cmd_str = (
                f'"{exe}" mc="true" debug="main" isDevEnv="true" '
                f'noupdate="true" paracraft://cmd/loadworld/530'
            )
            client._proc = subprocess.Popen(
                cmd_str,
                cwd=str(scripts_dir),
                startupinfo=si,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        else:
            raise RuntimeError(f"Unsupported OS for native launch: {platform.system()}")

        deadline = time.time() + wait_seconds
        while time.time() < deadline:
            info = client.health(timeout=2.5)
            if info is not None:
                # Wait briefly for worldEntered if launching into 530
                if info.get("worldEntered") or (deadline - time.time()) < (wait_seconds - 20):
                    return client
            time.sleep(1.5)
        raise TimeoutError(f"Timed out waiting {wait_seconds}s for paracraft-cli on port {port}")


def probe_video_duration(mp4_path: Path) -> float:
    ffprobe = shutil.which("ffprobe")
    if not ffprobe:
        ffmpeg = shutil.which("ffmpeg")
        if ffmpeg:
            proc = subprocess.run([ffmpeg, "-i", str(mp4_path)], capture_output=True, text=True)
            duration = proc.stderr.partition("Duration: ")[2].partition(",")[0].split(":")
            if len(duration) == 3:
                hours, minutes, seconds = map(float, duration)
                return hours * 3600 + minutes * 60 + seconds
        return 0.0
    proc = subprocess.run(
        [
            ffprobe, "-v", "error", "-show_entries", "format=duration",
            "-of", "default=noprint_wrappers=1:nokey=1", str(mp4_path),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    try:
        return float(proc.stdout.strip())
    except ValueError:
        return 0.0


def build_round_montage(
    clips: list[tuple[str, Path, Path | None]],
    out_mp4: Path,
    out_index_json: Path,
) -> dict[str, Any] | None:
    """Cross-platform ffmpeg montage builder (replaces macOS-only editor-montage.swift)."""
    ffmpeg = shutil.which("ffmpeg")
    valid = [(cid, p, cover) for cid, p, cover in clips if p.is_file() and p.stat().st_size > 0]
    if not ffmpeg or not valid:
        return None

    out_mp4.parent.mkdir(parents=True, exist_ok=True)
    concat_file = out_mp4.parent / f".concat_{out_mp4.stem}.txt"
    lines = []
    chapters: dict[str, dict[str, Any]] = {}
    cursor = 0.0
    for cid, p, cover in valid:
        dur = probe_video_duration(p)
        # Escape single quotes for ffmpeg concat demuxer
        posix = p.resolve().as_posix().replace("'", "'\\''")
        lines.append(f"file '{posix}'")
        chapters[cid] = {
            "clip": p.name,
            "start": round(cursor, 3),
            "end": round(cursor + dur, 3),
            "duration": round(dur, 3),
            "cover": cover.name if cover and cover.is_file() else "",
        }
        cursor += dur
    concat_file.write_text("\n".join(lines) + "\n", encoding="utf-8")

    try:
        cmd = [
            ffmpeg, "-y", "-f", "concat", "-safe", "0", "-i", str(concat_file),
            "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart", "-crf", "23",
            str(out_mp4),
        ]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            return None
        index = {
            "video": out_mp4.name,
            "duration": round(cursor, 3),
            "chapters": chapters,
        }
        out_index_json.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        return index
    finally:
        concat_file.unlink(missing_ok=True)
