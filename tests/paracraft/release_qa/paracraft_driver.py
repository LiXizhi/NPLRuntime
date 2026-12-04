#!/usr/bin/env python3
"""Cross-platform (Windows & macOS) hybrid Paracraft QA driver.

Supports two execution modes:
1. Background Zero-Disruption Mode (default):
   - Never hijacks OS mouse or keyboard (zero global SendInput / CGEvent).
   - Launches an isolated background instance (SW_SHOWNOACTIVATE on Windows,
     hidden LSUIElement Cocoa window on macOS) and drives gameplay like a human
     via `HumanInputBridge` (`ui_inspect` + `human_input`) over paracraft-cli HTTP.
2. Unattended Foreground CUA Mode (`foreground=True` on scheduled overnight runs):
   - Launches an isolated visible window so OS-level CGEvent / ScreenCaptureKit
     helpers can exercise physical window/Retina/IME paths alongside CLI actions.

Video encoding:
- Uses `ffmpeg` when available on PATH, and automatically compiles/uses native
  macOS AVFoundation Swift helpers (`encode-mp4-mac.swift` & `editor-montage.swift`)
  when `ffmpeg` is absent.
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

from PIL import Image


REPO_ROOT = Path(__file__).resolve().parents[3]


def is_windows() -> bool:
    return platform.system().lower() == "windows"


def is_macos() -> bool:
    return platform.system().lower() == "darwin"


def find_ffmpeg() -> str | None:
    found = shutil.which("ffmpeg")
    if found:
        return found
    for extra in ("/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg"):
        if Path(extra).is_file():
            return extra
    return None


def ensure_mac_swift_tool(swift_src: Path, bin_name: str) -> Path | None:
    if not is_macos() or not swift_src.is_file():
        return None
    swiftc = shutil.which("swiftc") or "/usr/bin/swiftc"
    if not Path(swiftc).is_file():
        return None
    out_bin = REPO_ROOT / "build" / "paracraft-qa" / "tools" / bin_name
    if out_bin.is_file() and out_bin.stat().st_mtime >= swift_src.stat().st_mtime:
        return out_bin
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run(
        [swiftc, "-O", "-parse-as-library", str(swift_src), "-o", str(out_bin)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"Failed compiling {swift_src.name}: {proc.stderr[-600:]}")
    return out_bin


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
    """HTTP client for paracraft-cli supporting human-input simulation & framebuffer media capture."""

    def __init__(self, port: int = 8099, host: str = "127.0.0.1") -> None:
        self.host = host
        self.port = port
        self.base_url = f"http://{host}:{port}/ajax/paracraft_cli"
        self._proc: subprocess.Popen[Any] | None = None
        self.world_path: str | None = None
        self.app_bundle: Path | None = None
        self.foreground: bool = False

    @property
    def pid(self) -> int | None:
        return self._proc.pid if self._proc is not None else None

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

    def ui_inspect(self, window: str | None = None, max_elements: int = 250, timeout: float = 20.0) -> dict[str, Any]:
        params: dict[str, Any] = {"maxElements": max_elements}
        if window:
            params["window"] = window
        return self.invoke("ui_inspect", params, timeout=timeout)

    def human_input(self, steps: list[dict[str, Any]], timeout: float = 60.0) -> dict[str, Any]:
        return self.invoke("human_input", {"steps": steps}, timeout=timeout)

    @classmethod
    def launch_macos_qa(
        cls,
        scripts_dir: Path,
        engine_dir: Path,
        round_dir: Path,
        port: int,
        locale: str,
        renderer: str = "auto",
        foreground: bool = False,
    ) -> "ParacraftClient":
        """Start an isolated macOS QA instance (hidden by default, visible when foreground=True)."""
        client = cls(port)
        client.foreground = foreground
        with socket.socket() as sock:
            if sock.connect_ex((client.host, client.port)) == 0:
                raise RuntimeError(f"Port {port} is already in use; refusing to reuse another client")
        source_app = engine_dir / "build/mac/bin/Paracraft.app"
        app = round_dir / "Paracraft QA.app"
        if app.exists():
            shutil.rmtree(app, ignore_errors=True)
        shutil.copytree(source_app, app, symlinks=True)
        client.app_bundle = app
        plist_path = app / "Contents/Info.plist"
        with plist_path.open("rb") as plist_file:
            plist = plistlib.load(plist_file)
        plist["CFBundleIdentifier"] = "io.paracraft.qa.foreground" if foreground else "io.paracraft.qa.background"
        if not foreground:
            plist["LSUIElement"] = True
        else:
            plist.pop("LSUIElement", None)
        with plist_path.open("wb") as plist_file:
            plistlib.dump(plist, plist_file)
        subprocess.run(["/usr/bin/codesign", "--force", "--sign", os.environ.get("PARACRAFT_QA_SIGN_IDENTITY") or "-", str(app)], check=True, capture_output=True)
        exe = app / "Contents/MacOS/Paracraft"
        profile = round_dir / "profile"
        profile.mkdir(exist_ok=True)
        env = {
            **os.environ,
            "PARACRAFT_QA_BACKGROUND": "0" if foreground else "1",
            "ALSOFT_DRIVERS": "null",
        }
        with (round_dir / "native-console.log").open("wb") as log:
            client._proc = subprocess.Popen(
                [
                    str(exe),
                    f"--renderer={renderer}",
                    f"dev={scripts_dir}",
                    f"writablepath={profile}/",
                    "mc=true",
                    "isDevEnv=true",
                    f"paracraft_qa_port={port}",
                    "noupdate=true",
                    "noclientupdate=true",
                    "bootstrapper=script/apps/Aries/main_loop.lua",
                ],
                cwd=round_dir,
                env=env,
                stdin=subprocess.DEVNULL,
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        try:
            deadline = time.monotonic() + 65
            while time.monotonic() < deadline:
                if client._proc.poll() is not None:
                    raise RuntimeError(f"QA process exited ({client._proc.returncode})")
                health = client.health(timeout=1.2)
                if health and health.get("pid") == client._proc.pid and health.get("worldEntered"):
                    break
                time.sleep(1.0)
            else:
                raise TimeoutError(f"QA process did not enter its initial world on CLI port {port}")
            writable = client.run_npl("return ParaIO.GetWritablePath()")
            if not isinstance(writable, str) or Path(writable).resolve() != profile.resolve():
                raise RuntimeError(f"QA writable profile mismatch: {writable!r}")
            # Wait briefly so FrontPage3DWorld's 650ms stageInitTimer finishes arming before Shutdown() cancels it
            time.sleep(1.0)
            language = "enUS" if locale == "en" else "zhCN"
            client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/Common/Translation.lua");
commonlib.gettable("MyCompany.Aries.Game.Common.Translation").ChangeLanguage("{language}");
local stage = commonlib.getfield("MyCompany.Aries.Creator.Game.Tasks.Community.Login.FrontPage3DWorld");
if stage and stage.isActive then stage.Shutdown(); end
local offline = NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/Community/Offline/CommunityOfflinePage.lua");
if offline then offline.ClosePage(); end
local login = NPL.load("(gl)Mod/WorldShare/cellar/MainLogin/MainLogin.lua");
if login then login:Close(); end
""")
            client.disable_click_to_continue()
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

    def disable_click_to_continue(self) -> None:
        """Disable /clicktocontinue and unfocused rendering throttling so QA always runs at full FPS."""
        self.run_npl("""
local GameLogic = commonlib.getfield("MyCompany.Aries.Game.GameLogic");
if GameLogic and GameLogic.RunCommand then
    pcall(GameLogic.RunCommand, "/clicktocontinue off");
elseif GameLogic and GameLogic.options and GameLogic.options.SetClickToContinue then
    pcall(GameLogic.options.SetClickToContinue, GameLogic.options, false);
end
System.options.disable_click_to_continue = true;
local att = ParaEngine.GetAttributeObject();
if att then
    att:SetField("Enable3DRendering", true);
    att:SetField("AutoLowerFrameRateWhenNotFocused", false);
    att:SetField("ToggleSoundWhenNotFocused", false);
end
NPL.load("(gl)script/apps/Aries/Desktop/GUIHelper/ClickToContinue.lua");
local ctc = commonlib.getfield("MyCompany.Aries.Desktop.GUIHelper.ClickToContinue");
if ctc then
    if ctc.Stop then ctc.Stop(); end
    if ctc.RemoveDelayMask then ctc.RemoveDelayMask(); end
end
return true;
""")

    def dismiss_startup_overlays(self) -> None:
        self.run_npl("""
local stage = commonlib.getfield("MyCompany.Aries.Creator.Game.Tasks.Community.Login.FrontPage3DWorld");
if stage and stage.isActive then stage.Shutdown(); end
local offline = NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/Community/Offline/CommunityOfflinePage.lua");
if offline and offline.ClosePage then offline.ClosePage(); end
local login = NPL.load("(gl)Mod/WorldShare/cellar/MainLogin/MainLogin.lua");
if login and login.Close then login:Close(); end
local UIWindowManager = commonlib.getfield("MyCompany.Aries.Game.mcml2.UIWindowManager");
if UIWindowManager and UIWindowManager.Close then
    UIWindowManager.Close("MainLogin.ShowLogin.V2");
    UIWindowManager.Close("FrontPage3DWorld.HUD.V2");
    UIWindowManager.Close("EscFramePage.ShowPage.V2");
end
local EscFramePage = commonlib.getfield("MyCompany.Aries.Creator.Game.Desktop.EscFramePage");
if EscFramePage and EscFramePage.ClosePage then EscFramePage.ClosePage(); end
return true;
""")
        self.disable_click_to_continue()

    def wait_for_world(self, world: Path) -> None:
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            if self._proc is not None and self._proc.poll() is not None:
                raise RuntimeError(f"QA process exited during world load ({self._proc.returncode})")
            health = self.health(timeout=1.2)
            if health and health.get("worldEntered") and health.get("worldPath"):
                if Path(health["worldPath"]).resolve() == world.resolve() and self.run_npl(
                    "return GameLogic.is_started == true and not ParaScene.GetAttributeObject():GetField('BlockInput', true)"
                ) is True:
                    self.dismiss_startup_overlays()
                    return
            time.sleep(1.0)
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
        ffmpeg = find_ffmpeg()
        mac_encoder = None if ffmpeg else ensure_mac_swift_tool(REPO_ROOT / "tests/paracraft/encode-mp4-mac.swift", "encode-mp4-mac")
        if not ffmpeg and not mac_encoder:
            raise RuntimeError("Neither ffmpeg nor macOS swiftc AVFoundation encoder is available")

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
            if ffmpeg:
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
            else:
                assert mac_encoder is not None
                cmd = [str(mac_encoder), "encode", str(fps), str(out_mp4), *[str(p) for p in captured_paths]]
            proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if proc.returncode != 0:
                raise RuntimeError(f"MP4 encode failed: {(proc.stderr or proc.stdout)[-600:]}")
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
            client.disable_click_to_continue()
            return client
        if not launch_if_missing:
            raise RuntimeError(f"No paracraft-cli listening on 127.0.0.1:{port}")

        if is_windows():
            exe = scripts_dir / "bin64" / "ParaEngineClient.exe"
            if not exe.is_file():
                exe = engine_dir / "build-win64" / "bin" / "ParaEngineClient.exe"
            if not exe.is_file():
                raise FileNotFoundError(f"ParaEngineClient.exe not found under {scripts_dir}/bin64 or {engine_dir}/build-win64/bin")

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
            raise RuntimeError(f"Unsupported OS for ensure_running: {platform.system()}")

        deadline = time.time() + wait_seconds
        while time.time() < deadline:
            info = client.health(timeout=2.5)
            if info is not None:
                if info.get("worldEntered") or (deadline - time.time()) < (wait_seconds - 20):
                    client.disable_click_to_continue()
                    return client
            time.sleep(1.5)
        raise TimeoutError(f"Timed out waiting {wait_seconds}s for paracraft-cli on port {port}")


def probe_video_duration(mp4_path: Path) -> float:
    ffprobe = shutil.which("ffprobe") or ("/opt/homebrew/bin/ffprobe" if Path("/opt/homebrew/bin/ffprobe").is_file() else None)
    if ffprobe:
        proc = subprocess.run(
            [
                ffprobe, "-v", "error", "-show_entries", "format=duration",
                "-of", "default=noprint_wrappers=1:nokey=1", str(mp4_path),
            ],
            capture_output=True, text=True, check=False,
        )
        try:
            return float(proc.stdout.strip())
        except ValueError:
            pass
    ffmpeg = find_ffmpeg()
    if ffmpeg:
        proc = subprocess.run([ffmpeg, "-i", str(mp4_path)], capture_output=True, text=True, check=False)
        duration = proc.stderr.partition("Duration: ")[2].partition(",")[0].split(":")
        if len(duration) == 3:
            try:
                hours, minutes, seconds = map(float, duration)
                return hours * 3600 + minutes * 60 + seconds
            except ValueError:
                pass
    mac_encoder = ensure_mac_swift_tool(REPO_ROOT / "tests/paracraft/encode-mp4-mac.swift", "encode-mp4-mac")
    if mac_encoder:
        proc = subprocess.run([str(mac_encoder), "duration", str(mp4_path)], capture_output=True, text=True, check=False)
        try:
            return float(proc.stdout.strip())
        except ValueError:
            pass
    return 0.0


def build_round_montage(
    clips: list[tuple[str, Path, Path | None]],
    out_mp4: Path,
    out_index_json: Path,
) -> dict[str, Any] | None:
    """Cross-platform montage builder (ffmpeg with automatic macOS AVFoundation Swift fallback)."""
    valid = [(cid, p, cover) for cid, p, cover in clips if p.is_file() and p.stat().st_size > 0]
    if not valid:
        return None

    ffmpeg = find_ffmpeg()
    out_mp4.parent.mkdir(parents=True, exist_ok=True)

    if ffmpeg:
        concat_file = out_mp4.parent / f".concat_{out_mp4.stem}.txt"
        lines = []
        chapters: dict[str, dict[str, Any]] = {}
        cursor = 0.0
        for cid, p, cover in valid:
            dur = probe_video_duration(p)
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

    # macOS fallback when ffmpeg is absent: if 1 clip, copy directly; if >1 clips, decode frames or use editor-montage-mac
    if len(valid) == 1:
        cid, p, cover = valid[0]
        shutil.copy2(p, out_mp4)
        dur = probe_video_duration(out_mp4)
        index = {
            "video": out_mp4.name,
            "duration": round(dur, 3),
            "chapters": {
                cid: {
                    "clip": p.name,
                    "start": 0.0,
                    "end": round(dur, 3),
                    "duration": round(dur, 3),
                    "cover": cover.name if cover and cover.is_file() else "",
                }
            },
        }
        out_index_json.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        return index

    montage_bin = ensure_mac_swift_tool(REPO_ROOT / "tests/paracraft/encode-mp4-mac.swift", "encode-mp4-mac")
    if not montage_bin:
        return None
    out_mp4.unlink(missing_ok=True)
    proc = subprocess.run(
        [str(montage_bin), "concat", str(out_mp4), *[str(p) for _, p, _ in valid]],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0 or not out_mp4.is_file():
        return None
    durs = json.loads(proc.stdout) if proc.stdout.strip() else []
    chapters = {}
    cursor = 0.0
    for idx, (cid, p, cover) in enumerate(valid):
        dur = float(durs[idx]) if idx < len(durs) else probe_video_duration(p)
        chapters[cid] = {
            "clip": p.name,
            "start": round(cursor, 3),
            "end": round(cursor + dur, 3),
            "duration": round(dur, 3),
            "cover": cover.name if cover and cover.is_file() else "",
        }
        cursor += dur
    index = {
        "video": out_mp4.name,
        "duration": round(cursor, 3),
        "chapters": chapters,
    }
    out_index_json.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return index
