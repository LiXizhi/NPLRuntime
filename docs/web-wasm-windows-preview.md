# Windows 本地编译 WebParacraft WASM 并预览项目 530

在 WSL2 Ubuntu 中编译 NPLRuntime，在 Windows 上启动 HTTP 服务，用浏览器打开项目 530（CodeBlockTest）。引擎和网页来自 NPLRuntime 的 `web/`，游戏脚本和资源从本机 Paracraft 目录读取。完成本地预览只需这两个目录。

第一次使用按第 1～5 节操作。**这台机器已经装好环境，下次从[编译引擎](#3-编译单线程-release-引擎)开始即可。** 只改了已挂载的 Lua 脚本时，保持服务运行并刷新网页即可。改了 C++ 时重新编译。

## 1. 确认目录和工具

| 用途 | 本次验证使用的位置 |
| --- | --- |
| 引擎源码 | Windows `F:\NPLRuntime`，在 WSL 中为 `/mnt/f/NPLRuntime`，分支 `unified-crossplatform` |
| 游戏脚本和资源 | `F:\paracraft_script`，含 `script/`、`config/`、`main150727.pkg`、`npl_packages/ParacraftBuildinMod.zip`、`assets_manifest.txt` |
| 工具链 | WSL 中的 `~/emsdk/emsdk`、`~/boost_1_85_0`、`~/.local/share/npl-wasm/cmake-env` |
| 编译缓存 | WSL 的 Linux 文件系统 `~/build/npl_unified_wasm` |
| 网页产物 | `F:\NPLRuntime\web\auto_generate_files\ParaCraftSingleThread.{js,wasm}` |

在 **Windows PowerShell** 中检查 WSL 版本、Windows 端 Python 和引擎分支。

```powershell
wsl -l -v
py -3 --version
git -C F:\NPLRuntime status --short --branch
```

实测使用 WSL2 Ubuntu 22.04（发行版名称 `Ubuntu`）和 Windows Python 3.11。新机器可以用 `wsl --install -d Ubuntu-22.04` 安装 Ubuntu，按提示完成重启和 Linux 用户初始化。后文的 `-d Ubuntu` 要与 `wsl -l -v` 显示的名称一致。Windows 端请先确认 `py -3` 可用，预览服务使用它启动。

如果还没有引擎源码，可以运行 `git clone --branch unified-crossplatform https://github.com/LiXizhi/NPLRuntime.git F:\NPLRuntime`。游戏资源目录也可以换成有完整资源包的桌面客户端目录。首次安装和编译会联网下载 SDK、Boost 和引擎依赖，打开项目 530 还需要能访问 Keepwork 及其资源 CDN。

## 2. 首次安装编译环境

在 PowerShell 运行 `wsl -d Ubuntu`。**本节的代码块均在同一个 Ubuntu Bash 终端中执行**。

### 基础工具和 CMake 3.31.10

```bash
set -e
sudo apt-get update
sudo apt-get install -y build-essential git curl ca-certificates bzip2 xz-utils \
    unzip patch pkg-config ninja-build python3-venv

cmake_env="$HOME/.local/share/npl-wasm/cmake-env"
mkdir -p "$HOME/.cache/npl-wasm"
python3 -m venv "$cmake_env"
"$cmake_env/bin/python" -m pip install --only-binary=:all: cmake==3.31.10
export PATH="$cmake_env/bin:$PATH"
cmake --version
```

### Emscripten 7.0.0 和 Node.js

```bash
mkdir -p "$HOME/emsdk"
cd "$HOME/emsdk"
if [ ! -d emsdk/.git ]; then
    git clone https://github.com/emscripten-core/emsdk.git emsdk
fi
cd emsdk
./emsdk install 7.0.0
./emsdk activate 7.0.0
source ./emsdk_env.sh
emcc --version
node --version
```

`emcc` 应显示 `7.0.0`。Node 随 SDK 安装，本次为 `v24.19.0`。项目构建脚本会在每次运行时加载 SDK 环境。

### Boost 1.85.0 的 WASM 静态库

```bash
cd "$HOME/.cache/npl-wasm"
curl -fL --retry 3 -o boost_1_85_0.tar.bz2 \
    https://archives.boost.io/release/1.85.0/source/boost_1_85_0.tar.bz2
echo '7009fe1faa1697476bdc7027703a2badb84e849b7b0baad5086b087b971f8617  boost_1_85_0.tar.bz2' | sha256sum -c -
tar -xjf boost_1_85_0.tar.bz2 -C "$HOME"
cd "$HOME/boost_1_85_0"
./bootstrap.sh
wasm_flags='-fexceptions -fdeclspec -sNO_DISABLE_EXCEPTION_CATCHING -pthread'
./b2 -j3 toolset=emscripten variant=release link=static runtime-link=static \
    exception-handling=off cxxstd=17 cxxflags="$wasm_flags" cflags="$wasm_flags" \
    linkflags="$wasm_flags" --layout=system --with-atomic --with-thread \
    --with-filesystem --with-system --with-chrono --with-serialization \
    --with-iostreams --with-locale --with-date_time stage
ls -lh stage/lib/libboost_{atomic,chrono,date_time,filesystem,serialization,thread,wserialization}.a
```

最后一行应列出引擎链接的七个库。回到 PowerShell 后再执行下一节。版本来源可查 [Emscripten 安装说明](https://emscripten.org/docs/getting_started/downloads.html)和 [Boost 1.85.0 官方校验值](https://archives.boost.io/release/1.85.0/source/boost_1_85_0.tar.bz2.json)。

## 3. 编译单线程 Release 引擎

在 **Windows PowerShell** 运行。第一条命令记录当前源码提交，便于后面核对产物。换了引擎目录时，调整两条命令中的路径。

```powershell
git -C F:\NPLRuntime rev-parse --short=12 HEAD
wsl -d Ubuntu --cd F:\NPLRuntime -- bash -lc 'set -o pipefail; export PATH="$HOME/.local/share/npl-wasm/cmake-env/bin:$PATH"; mkdir -p ~/.cache/npl-wasm && JOBS=3 ./scripts/dev_web.sh build 2>&1 | tee ~/.cache/npl-wasm/full-build.log'
if ($LASTEXITCODE -ne 0) { throw 'WASM 编译失败，请查看 full-build.log' }
```

首次构建会自动配置 CMake、准备 Emscripten ports、编译 MuJoCo 和 ONNX，再链接并优化引擎。本机给 WSL 分配了约 8 GiB 内存，使用 3 个并行任务。ONNX 有自己的进度计数。主构建显示 `100% Linking` 时，WASM 优化仍可能在运行。成功的构建会返回**退出码 0**，日志以这两行收尾。

```text
[100%] Built target ParaCraftSingleThread
[dev_web] copied ParaCraftSingleThread.js/.wasm -> /mnt/f/NPLRuntime/web/auto_generate_files
```

同一条命令会复用编译缓存。需要在另一个终端跟踪进度时，运行 `wsl -d Ubuntu -- bash -lc 'tail -f ~/.cache/npl-wasm/full-build.log'`。产物必须使用同一次编译生成的 JS 和 WASM。[构建脚本](../scripts/dev_web.sh)

## 4. 启动网页并打开项目 530

在 **Windows PowerShell** 运行。按本机实际目录设置开头三个变量。下方命令会在浏览器打开预览页，并在当前终端持续提供服务。按 `Ctrl+C` 停止。

```powershell
$runtimeRoot = 'F:\NPLRuntime'
$gameRoot = 'F:\paracraft_script'
$port = 8088

Set-Location -LiteralPath $runtimeRoot
$rootQuery = [uri]::EscapeDataString(((Resolve-Path -LiteralPath $gameRoot).Path.Replace('\','/').TrimEnd('/') + '/'))
$url = "http://127.0.0.1:$port/npl/webparacraft/keepwork/local.html?searchroot=$rootQuery&searchpath=script/&pid=530"
py -3 -u .\scripts\serve_webparacraft.py --root .\web --searchroot $gameRoot --host 127.0.0.1 --port $port --open-url $url
```

使用上述目录时，也可以直接[打开本地项目 530](http://127.0.0.1:8088/npl/webparacraft/keepwork/local.html?searchroot=F:/paracraft_script/&searchpath=script/&pid=530)。`--root` 指向包含新引擎的网页目录，`--searchroot` 指向游戏资源目录，`searchpath=script/` 让运行时读取本地脚本。如果 8088 已运行本次服务，直接打开链接即可。若被其他程序占用，把 `$port` 改为可用端口再启动。[预览服务](../scripts/serve_webparacraft.py)

## 5. 验收本次构建

1. 浏览器标题出现 **CodeBlockTest（只读）** 和 **项目 ID 530**，画布中能看到玩家角色、方块和底部工具栏。只有加载提示时，世界仍在初始化。
2. 在开发者工具的 **Network** 中刷新页面，确认同一条本地地址下的 `ParaCraftSingleThread.js` 和 `ParaCraftSingleThread.wasm` 均成功加载，WASM 响应类型为 `application/wasm`。
3. 要确认服务提供的是刚编出的文件，保持服务运行，在**另一个 PowerShell** 中执行下面的检查。若换了目录或端口，同步修改前两行。

```powershell
Set-Location -LiteralPath 'F:\NPLRuntime'
$port = 8088
@'
from hashlib import sha256
from pathlib import Path
import sys
from urllib.request import urlopen

base = f"http://127.0.0.1:{sys.argv[1]}/npl/webparacraft/auto_generate_files/"
for ext in ("js", "wasm"):
    name = f"ParaCraftSingleThread.{ext}"
    local = sha256((Path("web/auto_generate_files") / name).read_bytes()).hexdigest()
    with urlopen(base + name, timeout=30) as response:
        received = sha256(response.read()).hexdigest()
    if received != local:
        sys.exit(f"SHA-256 mismatch: {name}")
    print(f"OK {name}  {local}")
'@ | py -3 - $port
```

**2026-11-25 实测**使用引擎提交 `f8e00335dec1`，Chrome 成功进入项目 530。该次 WASM 为 50,746,860 字节，SHA-256 为 `bafb9848070df28bfe436bd78f364ffb84b50769f36a78fb7d4e843930e0d1bf`。以后重新构建时，用当次的本地文件与 HTTP 响应比较。
