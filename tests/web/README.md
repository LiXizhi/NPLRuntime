# Browser tests

## Paracraft shader presets

Serve the local [WebAssembly build](../../docs/web-dev-workflow.md) and open Project 530 through Python Playwright. With Chromium installed for Playwright, run the following from the repository root.

```powershell
$url = "http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&pid=530"
python tests/web/test_shader_presets.py $url --renderer webgl2 --captures build/paracraft-qa/webgl2
python tests/web/test_shader_presets.py $url --renderer webgl2 --without-float-blend --captures build/paracraft-qa/half
python tests/web/test_shader_presets.py $url --renderer webgpu --captures build/paracraft-qa/webgpu
```

Each run checks the selected backend and reads the active preset from NPL (Neural Parallel Language). The test visits levels 1–11, checks that unsupported requests keep the prior selection, resizes with exposure and temporal filtering active, checks their overrides, then switches to level 0 and back to 1. It expects a build that supports level 9. The WebGPU run also checks for rejected command buffers when switching between full-size, quarter-size and one-pixel render targets.

The second WebGL2 run simulates a browser without `EXT_float_blend` and checks that the engine creates a half-float render target. Inspect the character in the middle of the level 9 screenshot (`08.jpg`). If only the shadow appears, check blending support on all active color attachments, including the depth channel. The simulation exercises format selection. Confirm the visible result on a device lacking the extension.

## Haqi

The launcher, terrain regression, and usage guide are in [tests/haqi](../haqi/README.md).
