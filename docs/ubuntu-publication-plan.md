# Paracraft international publication plan for Ubuntu and Linux

**Draft · 13 December 2026 · Ubuntu 24.04 LTS, x86-64**

Start with a downloadable AppImage beta. Once users can install, create a world and upgrade without losing work, submit a Flatpak to Flathub and a Snap to the Ubuntu Snap Store. Evaluate Steam and Steam Deck after the desktop release is stable. All package names and store identifiers below are proposals.

## Product and audience

**Paracraft — Create 3D Worlds, Animations and Games**

Build a world with blocks, animate a character, then make the scene interactive with visual programming or NPL (Neural Parallel Language).

Lead with a short English tutorial for creators, students and teachers. Demonstrate one finished project that users can open and remix offline. Show multiplayer, AI tools, physics and robotics only where the shipped build and international services support them.

## What works today

On 12 December 2026, the native SDL2/OpenGL client loaded Project 530 (CodeBlockTest) on Ubuntu with an NVIDIA RTX PRO 5000 Blackwell. The X11 test used Mesa Zink over NVIDIA Vulkan. Both native and Chrome WebGL 2 rendered the scene at `/shader 9` after the projection correction. The [WebAssembly workflow](web-dev-workflow.md) provides a comparison build.

Run the [Ubuntu development launcher](../tests/ubuntu/launch_paracraft_530.sh) from the repository root with the sibling ParaWorld checkout and assets available.

```bash
./tests/ubuntu/launch_paracraft_530.sh --build-only
./tests/ubuntu/launch_paracraft_530.sh --run-only
# Optional on remote X11 desktops with NVIDIA Vulkan and Mesa Zink
./tests/ubuntu/launch_paracraft_530.sh --run-only --nvidia
```

This test used a development checkout. A clean install, offline startup, the English first-run experience, AMD and Intel graphics, and upgrades still need verification.

## Before public distribution

- [ ] **Resolve licensing.** The [runtime README](../README.md) says MIT, while the [license file](../LICENSE) contains GPLv2. Confirm the applicable terms with the rights holders and align the documentation. If distributing under GPLv2, plan how to provide corresponding source under [section 3](https://spdx.org/licenses/GPL-2.0-only.html). Record redistribution rights and required notices for the scripts, libraries, fonts, textures, audio and sample worlds separately.
- [ ] **Review the international experience.** Use the existing `config/Aries/creator/language/paracraft_enUS.po` catalog in ParaWorld. Check English onboarding, tutorials, menus, errors, help and store materials. Test Keepwork sign-in, downloads and multiplayer from outside China, including service outages. Review privacy, account requirements and age-appropriate defaults before enabling online features.
- [ ] **Choose publisher identities.** Confirm ownership of the publisher accounts and domain, check package name availability, and agree on support and issue-reporting links before reserving identifiers.

## Phase 1 — Standalone AppImage beta

1. Build `build-client/bin/ParaCraftSDL2` from a recorded engine revision. Pin the matching ParaWorld scripts and assets. Follow [AppImage compatibility guidance](https://docs.appimage.org/reference/best-practices.html) and build on the oldest supported base.
2. Stage a read-only application tree from an explicit file list. Include only the runtime libraries and content needed by this edition. Leave graphics drivers to the host. Exclude developer settings, credentials, logs, caches and personal worlds.
3. Add a production launcher that resolves files relative to the installation, starts in English on first use and opens the normal home screen. Remove development flags and forced loading of Project 530. Keep the test launcher available for regression checks.
4. Store worlds and mods under `$XDG_DATA_HOME/paracraft` (default `~/.local/share/paracraft`). Use the corresponding XDG config and cache directories for preferences and temporary files. Use persistent per-app storage in sandboxed builds. Keep worlds out of disposable caches.
5. Publish a versioned AppImage, SHA-256 checksum, notices, installation instructions and known issues on the official website after the checks below pass. Collect beta feedback through [itch.io](https://itch.io/docs/creators/getting-started) and the project issue tracker.

Use this proposed layout as a starting point for the clean-install asset audit.

```text
Paracraft/
├── bin/ParaCraftSDL2
├── lib/
├── main.pkg
├── main_mobile_res.pkg
├── main150727.pkg
├── assets_manifest.txt
├── npl_packages/
├── config/
├── fonts/
└── licenses/
```

Keep future packaging scripts under `tests/ubuntu/`. Share the staging step across `build_appimage.sh`, `build_flatpak.sh`, `build_snap.sh` and an optional `build_deb.sh`. Put the desktop entry, icon and AppStream metadata in `tests/ubuntu/package/`. Only the development launcher exists today.

## Phase 2 — Linux stores

| Channel | Audience and release steps |
| --- | --- |
| [Flathub](https://docs.flathub.org/docs/for-app-authors/submission) | Reach multiple Linux distributions. Confirm the proposed ID `cn.paracraft.Paracraft`, package the app with a Flatpak runtime, test sandbox permissions and submit English metadata, screenshots, icon and desktop entry. |
| [Ubuntu Snap Store](https://snapcraft.io/docs/releasing-your-app/) | Reach Ubuntu users through [App Center](https://ubuntu.com/desktop/docs/en/24.04/explanation/snap-and-deb-packages/). Register the proposed name `paracraft`, build a strictly confined Snap, test the beta channel and [promote the tested revision](https://documentation.ubuntu.com/snapcraft/9.0/how-to/publishing/manage-revisions-and-releases/) to stable. |
| [itch.io](https://itch.io/docs/creators/getting-started) | Offer the Linux download to independent creators. Consider a browser demo after testing a hosted build without the local development server. |
| Optional Debian package | Provide a downloadable `.deb` for managed Ubuntu classrooms if administrators request it. Inclusion in Ubuntu's official repositories requires a separate process. |

Check [Flathub requirements](https://docs.flathub.org/docs/for-app-authors/requirements) before submission. They cover English localization, redistribution rights and AI use. A human maintainer must write the manifest without AI assistance and handle the submission pull request and review correspondence. Inventory and disclose any covered AI-generated material included in the application or packaging.

Let each store update its installed application files. Test graphics, audio, network access, file import and export with minimal permissions. Verify that store upgrades preserve local work.

### Proposed installation commands after publication

These examples assume the names are approved and the appropriate store is configured. Choose one distribution method. For the AppImage, substitute the downloaded filename.

```bash
# Standalone download
chmod +x Paracraft-x86_64.AppImage
./Paracraft-x86_64.AppImage

# Ubuntu Snap Store
sudo snap install paracraft

# Flathub
flatpak install flathub cn.paracraft.Paracraft
```

## Phase 3 — Steam and Steam Deck

Evaluate a shared Windows and Linux listing for animation, modeling and educational use. [Steam Direct](https://partner.steamgames.com/steamdirect) currently charges US$100 per product. Confirm eligibility, onboard the publisher, prepare platform-specific builds and test the [Steam Linux runtime](https://partner.steamgames.com/doc/store/application/platforms/linux). Check controller navigation, text entry, UI scaling and suspend/resume on a physical Steam Deck before advertising support.

## Release checklist for each format

- [ ] Install as a new user on a clean machine with no source checkout, developer libraries or local asset server. Launch from the desktop menu where available.
- [ ] Start offline, create and save a world, close the app, reopen the world and export it. Test importing a file from outside the sandbox.
- [ ] Test X11 and Wayland on NVIDIA, AMD and Intel. Verify automatic quality selection and a lower preset on integrated graphics. Compare Project 530 at `/shader 9` on capable hardware and check for the horizontal shadow line.
- [ ] Upgrade from the previous test release, verify worlds, mods and settings, then rehearse rollback with a backup. Confirm uninstall behavior and document how users can retain their work.
- [ ] Record build revisions, package hashes, test results, screenshots and known limitations. Link the [release QA procedure](paracraft-release-qa.md) and publish only the tested artifact.
