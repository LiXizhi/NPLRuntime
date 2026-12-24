# NplOce for the Windows x64 client

This standalone CMake project builds a dynamic NPL plug-in. The main runtime can keep `NPLRUNTIME_OCE=OFF`. The Windows entry point resolves the current NPL state through `ParaGlobal_GetLuaState` so the address stays pointer-sized. The 32-bit client continues to use `plugins/nploce.dll`.

## Prepare the sources

Run the commands from the NPLRuntime repository root in an x64 MSVC developer PowerShell. Use Ninja and CMake 3.31.x. The OCE sources rely on policies removed in CMake 4.

- Build the x64 Release client first or pass `-DLUA_LIB=<path to x64 lua.lib>` at configure time. The default is `build-win64/lib/Release/lua.lib`. Use the import library that matches the client's `lua.dll`.
- Provide Boost headers through `BOOST_ROOT`, `bin/boost` or `-DBOOST_INCLUDE_DIR=<directory containing boost/version.hpp>`. The build was tested with Boost 1.87.
- Obtain access to the separate NplOce and NplOce-Deps repositories. Set `NPLOCE_REPO` and `NPLOCE_DEPS_REPO` to their clone URLs. The commands below create fresh checkouts at the tested revisions. Skip this step if you already have the sources in these locations.

```powershell
$plugin = 'NPLRuntime/Plugins/NplOce'
git clone $env:NPLOCE_REPO "$plugin/NplOce"
git -C "$plugin/NplOce" checkout --detach f14585a0d490d88236ef8e701f2c927dce05eafd
git clone $env:NPLOCE_DEPS_REPO "$plugin/NplOce-Deps"
git -C "$plugin/NplOce-Deps" checkout --detach c20896237c56f102a2c8565b6c96e9a4c65e27bd
```

## Build and install

When the default CMake is version 4, use an isolated CMake 3.31 installation for this PowerShell session. You can skip the first command if the local tool already exists.

```powershell
python -m pip install --only-binary :all: cmake==3.31.10 --target build-win64/NplOce/cmake3
$env:Path = (Resolve-Path 'build-win64/NplOce/cmake3/cmake/data/bin').Path + ';' + $env:Path
```

Build the plug-in and install it in the client directory.

```powershell
$plugin = 'NPLRuntime/Plugins/NplOce'
$build = 'build-win64/NplOce/release'
$client = (Resolve-Path '../paracraft_script').Path
cmake -S "$plugin/Win64" -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build $build --target nploce --parallel 8
cmake --install $build --component CAD --prefix $client
```

Set `$client` to the Paracraft working directory. Close any client that has loaded the plug-in before installing. The CAD component installs only `bin64/nploce.dll`. The client needs its usual x64 `lua.dll` and the NPL CAD loader that selects `bin64/nploce.dll` for x64 processes. OCE, FreeType and HarfBuzz are linked statically.

## Stage a Windows package

To test the installation without replacing a client's plug-in, install the CAD component in a staging directory.

```powershell
cmake --install $build --component CAD --prefix "$build/stage"
```

For a pure x64 installation, place the staged `bin64/nploce.dll` beside `ParaEngineClient.exe`. A dual-architecture installation retains `plugins/nploce.dll` for x86 and adds `bin64/nploce.dll` for x64.

## Check the result

In a dual-architecture Paracraft checkout, start a fresh x64 test client with `bin\paracraft-cli-530.bat --new-instance`. Use Paracraft CLI `run_npl_code` to load the plug-in through the NPL CAD loader.

```lua
assert(jit.arch == "x64")
local connection = NPL.load("Mod/NplCad2/NplOceConnection.lua")
connection.load({npl_oce_dll = "bin64/nploce.dll"}, function(ok)
    assert(ok)
end)
```

Check `tail_log` for `Plug-in loaded: bin64\nploce.dll`. Registration is asynchronous. Once it completes, run this second NPL snippet. The tested revisions returned 12 edges for the box and 16 after subtraction.

```lua
assert(NPL.load("Mod/NplCad2/NplOceConnection.lua").is_loaded)
local box = NplOce.cube(1.2, 1.2, 1.2)
local ball = NplOce.sphere(0.76)
assert(not box:IsNull() and not ball:IsNull())
local cut = NplOce.difference(box, ball)
assert(cut and not cut:IsNull())
local before, after = box:getEdgeCount(), cut:getEdgeCount()
assert(after > 0 and after ~= before)
return {boxEdges = before, cutEdges = after}
```

For a visual check, open a writable test world and run the following NPL code in a CAD code block.

```lua
createNode("demo", "#43a7c1", true)
cube("union", 1.2, "#43a7c1")
sphere("difference", 0.76, "#43a7c1")
```

Verify the cube has openings on its faces. Confirm a new ParaX model appears in the world's `blocktemplates/nplcad` directory. The tested sources support STL and glTF export. The STEP and IGES writers in this NplOce revision return false.
