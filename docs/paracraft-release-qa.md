# Paracraft release QA

Use a clean application profile to validate the new-player journey, then run the existing native regression suite against the same release candidate. The offline macOS smoke batch exercises first launch, language selection, blank sign-in feedback, graphics controls, local terrain selection, blank-name feedback, world entry, minimap zoom, inventory categories, the hotbar, settings, local save and reopening. It attempts right-click block placement and records the visible outcome.

## Background visual baseline on macOS

Capture the Metal framebuffer from a separate client, unique CLI port and disposable profile. The capture requires the canonical macOS build, the sibling ParaWorld checkout, Python with Pillow and an H.264-capable FFmpeg. Choose a new output directory for each capture.

```bash
python3 tests/paracraft/release_qa/visual_baseline.py --output build/paracraft-qa/report/media/visual-candidate
```

Review at least 10 distinct workflow clips and 30–50 labeled stills. Check the visible subject at every checkpoint, including the selected category, model, camera position or scene change. A successful command can leave another window covering the scene. Reject occluded or ambiguous captures and record the coverage gap. Video posters and montage frames do not contribute to the count.

The recorder writes candidate workflows to `capture.json`. After review, publish the accepted rows in `build/paracraft-qa/report/visual-baseline.json` under `workflows`, with the matching integer ledger `round`, alongside `environment`, `scope`, `findings` and `method`. Store media paths relative to the report directory for portability. Regenerate the HTML with `python3 tests/paracraft/release_qa/render_h5_report.py`. Raw native suite captures stay in the run artifacts until reviewed.

## Routine cadence and dated reports

| When | Scope | Evidence to keep |
| --- | --- | --- |
| Each change | Run fast unit and integration tests for affected code and its permanent regressions. Exercise startup or save/reopen when the change touches those paths. | Exact engine and script revisions, failing fixture and command |
| Nightly on active branches | Run permanent white-box regressions (`CTest`) plus the anthropomorphic 50/50 E2E pass: thoroughly test hot Git commits and deep-dive one branch while cooling down stable modules. Because releases do not ship daily, cross-rotate **target surface × locale** across days (e.g., Simplified Chinese Android → English WebParacraft WASM → Windows / macOS Metal & OpenGL) and vary scenes, skins, and camera angles so consecutive reports never repeat identical screenshots. | Dated bilingual CDN report (`publish_round_report.py`), fresh visual angles, first failure and independent retest |
| Weekly and before a release candidate ships | Unify the Paracraft Weekly Showcase with Release QA: stage rich 3D sets for every newly developed feature, compose trailer MP4s, looping animated WebPs and sliding-wipe comparisons (`trailer_composer.py`), refresh the reviewed visual baseline, rotate renderers and exercise the end-to-end editor journeys. | Master showreel + per-feature trailer MP4s/animated WebPs and 50+ SHA-1-deduplicated captures published via `publish_round_report.py` |
| Each release candidate | Check installer/update, physical input and IME, offline recovery, multiplayer and movie export on their target platforms. | Each release gate has a result or an explicit open check and owner |

Use the run timestamp for the date. Each round writes a portable pair under `build/paracraft-qa/report/dated/YYYYMMDD/round-NNN/`. For December 1 the filenames are `paracraft_nplruntime_qa_20261201.md` and `paracraft_nplruntime_qa_20261201.html`. Referenced media live under `assets/` with content-hashed names. The cumulative report links to the latest dated pair. Open a previous round's folder to compare. Record the first failing result even when a retry passes, and verify each fix against the original reproduction.

### CDN publication and DingTalk notification

Use **NPL** in test descriptions, both report editions, image captions, and DingTalk summaries.

Complete the bilingual `reader.json` after reviewing the round's captures. Run the publisher for every round, including rounds with failures.

```bash
python3 tests/paracraft/release_qa/publish_round_report.py <round-dir>/reader.json
```

The recurring DingTalk destinations are **玩学课程** (external group, use the **深圳市帕拉卡科技有限公司** DWS profile) and **keepwork运营** (use the **雄安国基创造互联网有限公司** DWS profile). On the QA host, retain `build/paracraft-qa/dingtalk-groups.json` as a JSON array with `name`, `group` (the verified `openConversationId`) and `profile` for each entry. To restore the configuration on a new host, use `dws profile list` and `dws chat +chat-search --profile <profile> --query <group-name> --page-all --format json`.

The publisher requires Keepwork upload access, Playwright for Python, and Chrome. It verifies the HTML and media over Keepwork CDN, opens both editions to check their language links and media, then sends the summary and both URLs to each group. The round's `published/` directory retains the URLs, browser results and delivery receipts. If delivery is pending, rerun the same publisher command to check the existing send task.

### Portable CDN export

1. Supply the actual HTTPS delivery prefix to stage the latest round locally.

   ```bash
   python3 tests/paracraft/release_qa/render_h5_report.py --cdn-root "$QA_CDN_ROOT"
   ```

2. Use the matching folder under `build/paracraft-qa/report/cdn-export/YYYYMMDD/round-NNN/`. Both documents contain absolute CDN media URLs. For an authorized deployment, upload **every path listed in `assets.json`** to the origin behind `$QA_CDN_ROOT/YYYYMMDD/round-NNN/`, preserving its `assets/` path. Use the correct content type for each extension, including GIF, WebP and MP4. Content-hashed assets can use immutable caching.
3. Fetch each asset through the delivery URL and compare its SHA-256 to its filename. Check image decoding and video seeking through the CDN. If any check fails, correct the asset and retry before exposing the reports.
4. Upload the dated Markdown and HTML last. Use revalidation for these documents, then reopen the public HTML and verify media requests use the delivery hostname. The publishable scope is the reviewed report bundle. The cumulative dashboard and local diagnostics stay in the workspace.

## Recurring editor QA

Run the four editor suites once per scheduled pass, whether QA runs daily or every few days. Alternate Simplified Chinese and English between passes on the same QA host. A Simplified Chinese pass runs all four suites in Simplified Chinese and generates a Chinese HTML report with one Chinese MP4. The next pass runs all four suites in English and generates an English HTML report with its own MP4. Use the same case order and acceptance criteria for both languages. Record the build and date so reviewers can see which language was tested on each candidate.

| Order | Suite | How to test | What to expect |
| --- | --- | --- | --- |
| 1 | Build | In a disposable small flat world, put a distinct block in the hotbar, place it, break it and place it again at the same target. | The target changes after each action. The final block is visible and can be checked after saving. |
| 2 | Code | Place and right-click a code block. Drag motion blocks into the workspace, run, stop and rerun. Exercise text code and invalid syntax. | The editor opens, graph blocks drive visible actor motion, and invalid text code produces feedback. |
| 3 | Movie | Place and right-click a movie block. Record an actor walking and jumping. Exercise playback, camera and actor tracks, timeline controls, and game video export in case-list order. | Recording adds keyframes, playback reproduces the action, keyed changes happen at the expected times, and game export yields a playable file. |
| 4 | BMAX | Select a local BMAX in the model picker, place it, open its properties, change its transform, and exercise movement. Save and reopen the world at the end of the pass. | The model appears at the target, its properties and changes are visible, and reopening preserves the model and prior edits. |

Use the ordered [editor case list](../tests/paracraft/editor-cases.tsv) for individual actions and expected outcomes. During the first pass, explore the flows, rehearse the input and check timing. During the evidence pass, use the rehearsed steps and capture placement, edits, and visible results. Record the rehearsal and final evidence as stages of the same language pass.

## Reproduce the macOS smoke run

1. Build the candidate in the canonical `build/mac` directory with `./build_linux.sh client`. Keep the candidate's ParaWorld assets in the sibling checkout, or set `PARAWORLD_ROOT`.
2. Run `tests/paracraft/launch-mac.sh`. It stages the canonical app, launches it under a stable, dedicated macOS bundle ID and prints a new run directory with its own writable profile. Set `PARACRAFT_QA_SIGN_IDENTITY` to an installed Apple Development signing identity to keep the local network permission across engine rebuilds. Set `QA_RENDERER=opengl` for the separate OpenGL variant. The harness uses the local developer asset tree and skips the updater. Inspect the run log for the packaged asset fallback path.
3. In the first call to the Codex Computer Use REPL, bind the full app path. Keep the window in the foreground at its default 1280 × 720 content resolution. The tested setup captures a 2560 × 1504 window including the title bar. The smoke replay starts at a fresh Simplified Chinese welcome screen and switches to English as one of its checks. The recurring editor pass follows the locale assigned to its own run.

   ```javascript
   var app = await cua.getApp('<run-directory>/Paracraft QA.app');
   ```

4. Load the replay module and step through its slices in order, using one Computer Use call per slice. A slice records each checkpoint independently and returns its elapsed time. If a tool call is interrupted, inspect the current screen and the existing checkpoint files before continuing. Relaunch with a fresh profile if the current state cannot be established.

   ```javascript
   var suite = await import('<absolute-repo-path>/tests/paracraft/smoke.mjs');
   var smoke = suite.createSmoke(app, '<run-directory>');
   nodeRepl.write(suite.replay);
   // Run one slice per tool call, advancing the index each time.
   nodeRepl.write(await smoke.run(...suite.replay[0]));
   ```

5. Generate the HTML report. The report contains its WebP screenshots and can be opened as a single file. Report generation needs Node.js, Swift/Vision on macOS and Python with Pillow and WebP support.

   ```bash
   mkdir -p build/paracraft-qa/tools
   swiftc tests/paracraft/ocr.swift -o build/paracraft-qa/tools/ocr
   python3 tests/paracraft/report.py <run-directory> \
       --ocr build/paracraft-qa/tools/ocr --output build/paracraft-qa/report-smoke.html
   ```

The report checks accessibility window titles, OCR text, inventory selection color and hotbar content. Verify review cases from their images. A manual review file maps case IDs to objects such as `{"status":"Pass","note":"The world name field visibly reads qa."}`. Pass it with `--review`. With `--gate`, report generation still writes the HTML and exits nonzero for any case that did not pass.

### Timing

On a disposable rehearsal instance, run `smoke.benchmark(['separate','combined','combined','separate'])` and repeat in reverse order on the same settled screen. Pass that run's `benchmark.json` to the report using `--benchmark`. This measures capture overhead. Checkpoint times also include UI input and intentionally exclude time between tool calls, app startup and report generation. Compare repeated runs on the same machine, asset set and renderer. Keep separate baselines for cold startup, world creation, and reopening an existing local world.

## Sequential smoke test

Start with the fresh profile from the launcher. Use one world throughout. Read down each table and compare the screen after each action. Record the first mismatch. If a later step requires a screen you cannot reach, mark it blocked.

### 1. Welcome and offline entry

| How to test | What to expect |
| --- | --- |
| Launch the app. Open the language menu and select English. | The welcome screen appears, the language list includes English, and the form changes to show Sign In and Create Offline. |
| Leave both credentials blank and click Sign In. | The form gives credential feedback and stays on the welcome screen. |
| Open graphics options, inspect the choices, then close the panel and click Create Offline. | Graphics options include Standard and Live Stage Lighting. Local Worlds opens with a New Local World control. |

### 2. World creation and minimap

| How to test | What to expect |
| --- | --- |
| From Local Worlds, click New Local World. Select the terrain tile used by the replay. | The chooser offers terrain options including Small Flat World and Floating Islands. Selecting the tile opens the World Name form. |
| Click Create and Enter World with the name blank. Dismiss the message, focus the name field and type qa. | The form asks for a world name. After entry, the field reads qa. |
| Submit the form. Once the world loads, use the minimap zoom controls in replay order. | The world title includes qa, the avatar and terrain appear, and the final minimap zoom reads 2×. |

### 3. Building and inventory

| How to test | What to expect |
| --- | --- |
| In qa, open the build inventory from the hotbar. Select Movie, Code, Bag, Logic, Decor, Tools and Templates in that order. | The inventory opens in edit mode. Each clicked tab takes the selection highlight. Templates displays Local templates. |
| Return to Build and select the light-colored block used in the replay. | The block icon appears in the first hotbar slot. |
| Close inventory. Right-click the ground beside the avatar. Compare the target with its pre-click appearance. | A new block is visible at the target. If the image shows only a camera change, leave placement unverified and proceed to Settings. |

### 4. Settings and environment

| How to test | What to expect |
| --- | --- |
| Press Escape in the world and click Settings. | World Menu includes Save World and Settings. The display panel shows UI Theme and Window Resolution. |
| Select Audio, Controls and Advanced in order. | Audio shows Master Volume. Controls shows Keyboard Shortcuts. Advanced shows Auto-Backup Folder. |
| Close settings, reopen the build inventory and select the environment panel. | Sky and Weather and Nature Guide are visible. Leave this screen open for the save batch. |

### 5. Local save and reopen

| How to test | What to expect |
| --- | --- |
| Press Escape, select Save World and click Save Locally. | The save dialog opens and the game reports Local save successful. |
| Press Escape, choose the exit action, inspect the dialog and confirm return to the welcome screen. | The dialog identifies the saved local version. The welcome screen offers Create Offline again. |
| Click Create Offline, locate the qa world card and open it. | Local Worlds lists qa and the qa world loads again. Verify block persistence separately against a confirmed placement. |

## Release gates and next batches

Continue after the five smoke batches. Start each extended batch with its own disposable fixture or platform profile. These are planned release checks.

| Order and batch | How to test | What to expect |
| --- | --- | --- |
| 6. World editing and input | Place a distinct block, break it, undo and redo, then save and reopen with the block visible. Repeat with mouse and trackpad. Check movement, jump, camera, flight and edit/play modes. | The player moves and jumps, the camera turns, and mode changes are visible. Breaking removes the block, undo restores it, redo removes it again. Place it once more before saving and check the same spot after reopening. |
| 7. Code and command blocks | Place one code block and one command block. Run a script that visibly moves an actor and a command that visibly changes time. Verify stop, error feedback and saved source. | The actor moves during execution and stops on request. The time command changes the lighting. An invalid command gives feedback, and reopening the block shows the saved source. |
| 8. Movie, animation and sound | Add an actor, camera keyframes and an audio cue. Play, scrub and reopen the timeline. Capture short video for motion and verify audio through the selected device. | Playback moves the actor and camera through their keyframes. Scrubbing to the middle shows the expected pose, the cue plays at its assigned time, and the saved sequence reopens. |
| 9. Assets and world management | Search by block ID and name. Import a known model/texture and place it. Verify a texture pack, template save/reuse, rename and Save As. Export a world, import it and verify content. | Both searches find the fixture block. The placed model and applied texture match the fixture. The reused template matches its original. The renamed, copied and imported worlds each open with the expected content. |
| 10. World simulation and physics | Use a seeded terrain fixture. Exercise weather transition, lighting/time, wildlife, doors, rails, redstone/pistons, collision and vehicle or rigid-body movement. | Lighting and weather change on command. The door, rail and piston respond to their triggers, solid terrain blocks passage, and the physics object moves as specified by the fixture. |
| 11. Account, cloud and multiplayer | Use dedicated QA accounts and a private fixture. Check register/sign-in/recovery, project discovery, publish/update/reopen, invitation or join, and two-client change visibility. Verify offline and reconnect behavior. | Both testers can access the private project. The second client sees the saved change, and reconnecting restores the shared world state. Recovery returns access to the test account. |
| 12. Platforms and packaging | Run the core journey on each shipping platform and renderer. Check installer/update, start from OS or URL, macOS Metal/OpenGL, Windows backend, WebGL2 local storage and mobile touch/resume. | The installed and updated builds launch. The saved world survives a browser reload or mobile background/resume. Each shipping renderer displays terrain and accepts input. |
| 13. Accessibility and localization | Check keyboard focus, CJK IME, small windows, UI scaling and all supported languages. Verify text and clipping at narrow layouts. | Focus reaches each tested control, committed CJK text survives reopening, and essential labels and buttons remain readable and operable at each tested size and language. |

Run the core offline journey for each candidate. Run the remaining high-priority batches before release, or record the affected platform, missing dependencies, and the specific case still open. An inventory or settings screenshot covers the interaction shown. Playback, code execution, simulation and persistence need their own result checks.

## Native regressions and source coverage

```bash
mkdir -p build/paracraft-qa/diagnostics
ctest --test-dir build/mac --output-on-failure --timeout 60 --parallel 4 \
    >build/paracraft-qa/diagnostics/ctest.log 2>&1
```

Pass the log to the report with `--ctest-log`. Report CTest execution counts, user-journey outcomes, and source coverage as separate measures. Source coverage needs an instrumented build and a graceful exit from the app so Clang flushes its counters.

For a macOS coverage build, preserve the existing canonical CMake flag values and append `-fprofile-instr-generate -fcoverage-mapping` to the C and C++ compiler flags and `-fprofile-instr-generate` to the relevant linker flags. Rebuild the candidate and regression targets. The QA launcher passes a distinct `LLVM_PROFILE_FILE` into the process by default. Run CTest with an absolute pattern such as `LLVM_PROFILE_FILE=/absolute/path/ctest-%m-%p.profraw`. Merge profiles with `xcrun llvm-profdata merge -sparse`, then use `xcrun llvm-cov report` with the instrumented Paracraft executable and `-object` for each contributing binary. Define exclusions for generated and vendor files and retain per-directory line and branch counts. Collect NPL execution separately from the ParaWorld checkout using an instrumented script runner, and measure JavaScript separately on the web target. Restore the saved CMake configuration after collecting coverage.

The final macOS smoke run used the pre-existing v1.2.175 developer build on Apple M3 Pro with Metal. Engine and ParaWorld checkouts had local changes. The runtime also loaded resource archives from the installed Paracraft app in /Applications. The final report records the result of the tested build, while the account, platform, installer and remaining editor gates still require their recorded outcomes.

## Editor release replay and video evidence

Run the editor cases in file order using [the bilingual case list](../tests/paracraft/editor-cases.tsv). Each row gives the actions and observable result in both languages. Reuse the same world within a run so the code actor, movie clip, and local BMAX can be checked after reopening. For a repeatable retest use a copy of a known world, and record the fixture in the report header.

1. Run `tests/paracraft/launch-mac.sh` and keep its run-directory output. The launcher assigns Simplified Chinese to the first run and alternates English and Simplified Chinese for later runs. The assigned locale is stored in the run's `locale` file. At the fresh welcome screen, run `tests/paracraft/editor-mac.sh <run-directory> language`. Confirm the UI visibly uses the assigned language. If scripted input cannot bring the window forward, select the language from the welcome screen menu and record that in the run notes.
2. Create a disposable small flat world. Stage a known windmill BMAX under its `blocktemplates/` and a short test WAV at the world root. For the English retest a copy of the saved Chinese world can serve as the fixture. Record that choice in the report.
3. For each editor video, run `tests/paracraft/editor-mac.sh <run-directory> <case-id>` in a terminal. Start from the screen described by the case, perform the actions and return to the terminal to press Enter after observing the result. ScreenCaptureKit records the isolated Paracraft window. macOS 15 or later and screen recording permission are required. For scripted input, append actions in logical window coordinates such as `move,405,540 right,405,540 wait,1`. Inspect each recording before marking the case passed.
4. Compare the recording with the expected result. Store the reviewed outcomes under `cases` in `editor-review.json`. Each reviewed case has `status` set to `pass`, `review` or `blocked`, a message in `zh-CN` and `en`, and a list of MP4 basenames under `clips`. The top-level `zh-CN` and `en` keys hold the run notes. Omitted cases appear as pending. Keep the original recordings in the run directory for repeatable report generation. The published report uses text and still images for evidence, with timestamps that open the relevant point in that run’s MP4.
5. Generate the result for the run’s assigned language using the commands below. Check the published image and video paths, open the MP4, and try timestamps near the start, middle and end. Listen to any audio cases before marking them passed. The game’s own video export has a separate case with its own output-file check.

Set `RUN_DIR` to the absolute run directory printed by the launcher and run from the repository root.

```bash
locale="$(cat "$RUN_DIR/locale")"
qa=build/paracraft-qa
python3 tests/paracraft/editor-montage.py "$qa/media/$locale" "$RUN_DIR"
python3 tests/paracraft/editor-report.py "$RUN_DIR" "$qa/report-$locale.html" \
    --video-index "$qa/media/$locale/video-index.json"
```

The montage follows case order and includes each referenced clip once. An alternate-language pass publishes into its own directory. Keep each HTML file alongside its matching `media/<locale>/` subtree when sharing it.

| Path under `build/paracraft-qa/` | Contents |
| --- | --- |
| `report-zh-CN.html` and `media/zh-CN/` | Simplified Chinese HTML, one `paracraft-qa-zh-CN.mp4`, still images and timestamp index |
| `report-en.html` and `media/en/` | English HTML, one `paracraft-qa-en.mp4`, still images and timestamp index |
| `report-smoke.html` | Offline smoke report with embedded WebP screenshots |
| `runs/` | New isolated test sessions with profiles, source clips, review files and logs |
| `archive/runs/` | Previous sessions and the original recordings used by the current reports |
| `tools/` and `diagnostics/` | Local QA binaries and new diagnostic output |

The current Simplified Chinese MP4 covers 23 clips in 5:29. The current English MP4 covers 15 clips in 2:10. Each starts at 00:00. The result notes in each report identify the editor checks that still need evidence.

## Cross-platform autonomous RSI QA (Windows & macOS, hybrid human-play & 50/50 daily smoke)

For daily autonomous QA across **Paracraft Creator**, **NPLRuntime C++**, and **WebParacraft (WASM)**, use the harness under `tests/paracraft/release_qa/`:

```bash
# Daily 30-minute smoke (~50% thorough new-commit playtest + ~50% weighted-random revisit across 48 features)
python3 tests/paracraft/release_qa/run_qa_round.py --plan-mode 50-50 --budget-minutes 30 --cua-mode background

# Full pre-release matrix across all suites
python3 tests/paracraft/release_qa/run_qa_round.py --plan-mode full-release
```

Key capabilities:
- **Mandatory pre-test sync & smart build**: before every round, automatically fetches and merges the latest remote commits in both `NPLRuntimeUnified` and `ParaWorld`, checks whether the canonical Release binary (`build-win64` on Windows, `build/mac` on macOS) is missing or older than the latest C++ commit, runs an incremental build (and deploys updated Windows Release runtime files to `ParaWorld/bin64/`), and then starts testing.
- **50% New-Commit + 50% Weighted-Random Revisit Planner (`daily_planner.py` + `feature_catalog.json`)**: tracks `last_qa_sha` watermarks per repository, converts 100% of newly submitted commits (including brand-new unmapped files/functions) into thorough playtest missions, lets repeatedly passing modules cool down so attention concentrates on hot Git churn and 1–2 deep-dive branches per round, and fills the remaining 50% daily budget via time-decayed weighted-random sampling across 48 product playbooks so no subsystem goes stale.
- **Cross-Platform × Cross-Locale Rotation & "QA Moments" Visual Freshness (`diversity.py`)**: keeps white-box `CTest` assertions deterministic while rotating **target surface × locale** across non-release days (`web-wasm`, `mobile-android`, `mobile-ios`, `desktop-windows`, `desktop-macos-metal`, `desktop-opengl` × `zh-CN` / `en`), all 18 MCML2 built-in skins, scenic stages, camera framing, and simulated user personas so consecutive daily QA feeds present fresh angles and expose cross-platform/i18n regressions.
- **In-engine Human Input & UI Accessibility Bridge (`HumanInputBridge.lua` + `human_playbooks.py`)**: inspects live MCML2/ParaUI bounding boxes (`ui_inspect`, flagging offscreen clipping and untranslated CJK strings) and drives real mouse clicks, drags, wheel scrolls, `WASD`/`Space` movement, and UTF-8/Emoji IME input via `CGUIRoot` without hijacking the host OS cursor in background mode (plus optional `--cua-mode foreground-cua` / `hybrid-unattended` for overnight OS/browser checks). Automatically runs `/clicktocontinue off` (`ClickToContinue.Stop()` + `Enable3DRendering=true`) across desktop and WebParacraft QA sessions so unfocused/background windows always run at full FPS.
- **Zero-dependency macOS MP4 fallback (`encode-mp4-mac.swift`)**: captures WebP stills from the engine framebuffer and encodes H.264 MP4 clips + montages with `ffmpeg` when installed or native macOS `AVFoundation` (`swiftc`) when `ffmpeg` is absent.
- **Guarded Auto-Fix & Push (`autofix_guard.py`)**: commits, rebases, and pushes verified surgical fixes (`<= 4` files, `<= 150` lines, outside protected build/IO/core paths, and strictly blocking binary media extensions `.webp`/`.png`/`.mp4`/`.webm`) directly to `origin/dev` and `origin/unified-crossplatform`, while automatically holding larger or riskier fixes on local `qa/hold-YYYYMMDD-*` branches and surfacing them at the top of the dated H5/Markdown report.
- **Code ↔ Bilingual User Guide ↔ QA Trinity RSI Loop (`publish_user_guide_cdn.py` + `docs/user-guide/{zh,en}/`)**:
  - Product documentation and QA evolve together in lockstep with full source-code visibility. Every daily `mission_plan.json` selects 1–2 `rsi_deep_dive_targets` (prioritizing newly modified branch features, then lowest `deep_dive_level` features) and resolves the active documentation language track (`zh` vs `en`) from the current Git branch or QA locale.
  - Verified unoccluded WebP screenshots and H.264 MP4 clips are published to Keepwork CDN (`https://cdn.keepwork.com/paracraft/docs/user-guide/{zh,en}/<slug>.<sha1[:10]>.{webp,mp4}`) via `python3 tests/paracraft/release_qa/publish_user_guide_cdn.py --lang <zh|en> --stage <slug>=<file> --sync-markdown`.
  - Local reference copies remain in gitignored `docs/user-guide/_local_media/{zh,en}/` for offline comparison in subsequent QA rounds, ensuring **zero binary media bloat in Git**.
- **Dynamic H5 report & living plan**: every round updates `build/paracraft-qa/report/dated/YYYYMMDD/round-NNN/paracraft_nplruntime_qa_YYYYMMDD.{md,html}`, `build/paracraft-qa/report/index.html`, and `build/paracraft-qa/QA_PLAN_LIVING.md`.

The macOS run uses Metal by default. It requires CMake and CTest on `PATH` and Python with Pillow. Install FFmpeg and Python Playwright with Chrome or Chromium for video and browser evidence. The report tracks automated suite results and the open checks for all 13 release gates, including physical input, accounts, multiplayer, and other shipping platforms. Earlier interactive smoke and editor captures remain available as historical evidence.

