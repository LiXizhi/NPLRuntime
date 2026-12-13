# Shiwei’s Tokyo research computer

This shared Ubuntu workstation is primarily for **Similarity Theory (相似原理)** research. It also runs native and Web Paracraft for graphics comparisons and simulation experiments.

Connect to Tailscale and find Tokyo under **Machines → Shared with me**. Use SSH for builds and experiments, or Remote Desktop (RDP) for the graphical workbench and Paracraft. Before a benchmark, check `nvidia-smi` for other GPU jobs and `df -h ~` for checkpoint space.

## Similarity Theory research

For Temporal Origin Alignment (TOA) experiments, use the separate `SimilarityTheory` repository. Read its `AGENTS.md` and the research roadmap at `lixizhi/SimilarityTheory/framework_v2/docs/SIMILARITY_CANONICAL_ARCHITECTURE.md` before choosing a model.

With the research Python environment active, use these commands to check the plugins, run the unit tests and start the workbench. Adjust the example checkout path if needed.

```bash
cd ~/lxzsrc/SimilarityTheory/lixizhi/SimilarityTheory/framework_v3
git rev-parse --short HEAD
python3 run.py list-plugins
python3 run.py test
python3 run.py ui --port 8770
```

Open `http://127.0.0.1:8770/` in the Tokyo desktop browser. Start long experiments in `tmux` so they keep running if SSH disconnects.

Check existing checkpoints and results before repeating a run. Record the commit, model, dataset version, split, seed, command and metrics in a small file under `results/`. Use validation data while tuning and reserve the blind test for the final model. Keep datasets, checkpoints and captures out of Git.

## Paracraft Project 530

Run graphical commands from a terminal inside the Ubuntu desktop. The engine lives in `~/lxzsrc/NPLRuntimeUnified` and the NPL scripts and assets in `~/lxzsrc/ParaEngine/ParaWorld`. Record both revisions if a research run uses Paracraft.

### Native Ubuntu

```bash
cd ~/lxzsrc/NPLRuntimeUnified
git log -1 --oneline
git -C ../ParaEngine/ParaWorld log -1 --oneline
nvidia-smi
JOBS=6 ./tests/ubuntu/launch_paracraft_530.sh --build-only
PARACRAFT_RT_STATS=1 ./tests/ubuntu/launch_paracraft_530.sh --run-only --nvidia
```

The launcher builds `build-client/bin/ParaCraftSDL2`. On the remote X11 desktop, `--nvidia` selects Mesa Zink over NVIDIA Vulkan. For a single VS Code task, choose **Ubuntu: Build and Run Project 530 (NVIDIA X11)**.

In **CodeBlockTest**, enter these commands one at a time. Compare the pool reflections before and after switching to level 10.

```text
/goto 19177 6 19191
/lookat 19176 4 19187
/shader 9
/shader 10
/shader status
```

Expect level 10 with Vulkan sky occlusion and reflections enabled. Check the terminal for `[BlockRT]` samples with nonzero water and metal counts. See the [Ubuntu troubleshooting and validation notes](../tests/ubuntu/README.md) if level 10 is unavailable.

### Web Paracraft

Run the [Web launcher](../tests/ubuntu/README.md#web-paracraft) from the Ubuntu desktop. Use `--nvidia` for the remote X11 session.

```bash
cd ~/lxzsrc/NPLRuntimeUnified
JOBS=6 ./tests/ubuntu/launch_web_paracraft_530.sh --nvidia
```

The launcher builds Web Paracraft, starts or reuses the local server on port 8088 and opens Project 530 in Chrome. Add `--run-only` to skip the build. Repeat the pool test. WebGL 2 should explain that ray tracing is unavailable and keep level 9 active.
