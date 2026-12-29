<#
.SYNOPSIS
  Build, test and stage a Windows 7 education client without deploying to a live client.
.EXAMPLE
  .\scripts\build_windows_win7.ps1 -Arch x86
.EXAMPLE
  .\scripts\build_windows_win7.ps1 -Arch x64 -CadCMake 'C:\tools\cmake-3.31\bin\cmake.exe'
.DESCRIPTION
  Requires MSVC 14.44, the Windows 10 SDK, CMake, Ninja, Python 3.9+ and
  static v143 Boost libraries. Pass a CMake 3.31 executable to also build
  the optional NPL CAD plugin from the NplOce and NplOce-Deps checkouts.
  Each invocation uses a fresh directory unless -OutDir is supplied.
  Only reuse an explicit directory to resume the same sources and SDK.
  The package contains native files only. Keep the existing NPL files and assets.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('x86','x64')][string]$Arch,
    [ValidateRange(1,32)][int]$Jobs = 4,
    [string]$VisualStudio,
    [string]$SdkRoot = "${env:ProgramFiles(x86)}\Windows Kits\10",
    [string]$SdkVersion,
    [string]$BoostRoot = "$PSScriptRoot\..\bin\boost",
    [string]$BoostLib,
    [string]$CadCMake,
    [string]$OutDir
)
$ErrorActionPreference = 'Stop'
function Invoke-CheckedTool([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

$Arch = $Arch.ToLowerInvariant()
$root = (Resolve-Path "$PSScriptRoot\..").Path
if (!$OutDir) { $OutDir = "$root\build\win7-v143\run-$(Get-Date -Format yyyyMMdd-HHmmss-fff)" }
if (!$VisualStudio) {
    $where = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $VisualStudio = & $where -products '*' -property installationPath |
        Where-Object { Test-Path "$_\VC\Tools\MSVC\14.44.*\bin\Hostx64\$Arch\cl.exe" } |
        Select-Object -First 1
}
if (!$VisualStudio) { throw 'MSVC 14.44 not found. Supply -VisualStudio pointing to the installation root.' }
$vc = Get-ChildItem "$VisualStudio\VC\Tools\MSVC" -Directory -Filter '14.44.*' |
    Where-Object { Test-Path "$($_.FullName)\bin\Hostx64\$Arch\cl.exe" } |
    Sort-Object Name -Descending | Select-Object -First 1
if (!$vc) { throw "Missing MSVC 14.44 $Arch tools" }
if (!$SdkVersion) {
    $SdkVersion = Get-ChildItem "$SdkRoot\Include" -Directory -Filter '10.*' |
        Where-Object { Test-Path "$($_.FullName)\cppwinrt\winrt\Windows.Devices.Bluetooth.Advertisement.h" } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
}
if (!$SdkVersion) { throw 'Install the Windows SDK with C++/WinRT headers.' }
if (!$BoostLib) { $BoostLib = "$BoostRoot\build_win32\stage\$Arch\lib" }
$BoostRoot = (Resolve-Path $BoostRoot).Path
$BoostLib = (Resolve-Path $BoostLib).Path
$out = (New-Item -ItemType Directory -Path $OutDir -Force).FullName
$build = Join-Path $out $Arch
$tools = $vc.FullName
$inc = "$SdkRoot\Include\$SdkVersion"
$lib = "$SdkRoot\Lib\$SdkVersion"
$settings = @{
    PATH = "$tools\bin\Hostx64\$Arch;$VisualStudio\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;$SdkRoot\bin\$SdkVersion\$Arch;$env:PATH"
    INCLUDE = "$tools\include;$inc\ucrt;$inc\shared;$inc\um;$inc\winrt;$inc\cppwinrt"
    LIB = "$tools\lib\$Arch;$lib\ucrt\$Arch;$lib\um\$Arch"
    VSCMD_ARG_TGT_ARCH = $Arch
    VCToolsInstallDir = "$tools\"
    VCToolsVersion = $vc.Name
    WindowsSdkDir = "$SdkRoot\"
    WindowsSDKVersion = $SdkVersion
    # A newer developer shell can inject flags such as /arch:AVX.
    CL = $null
    _CL_ = $null
    LINK = $null
    _LINK_ = $null
    CFLAGS = $null
    CXXFLAGS = $null
    LDFLAGS = $null
}
$previous = @{}
try {
    foreach ($key in $settings.Keys) {
        $previous[$key] = [Environment]::GetEnvironmentVariable($key)
        [Environment]::SetEnvironmentVariable($key, $settings[$key])
    }
    $configure = @('-G','Ninja','-DCMAKE_BUILD_TYPE=Release','-DCMAKE_C_COMPILER=cl.exe',
        '-DCMAKE_CXX_COMPILER=cl.exe',"-DBOOST_ROOT=$BoostRoot")
    Invoke-CheckedTool cmake (@('-S',"$root\NPLRuntime",'-B',$build) + $configure + @(
        "-DBoost_LIBRARY_DIR_RELEASE=$BoostLib",'-DPARAENGINE_CLIENT_DLL=ON',
        '-DNPLRUNTIME_ISOLATE_CLIENT_OUTPUT=ON',
        '-DNPLRUNTIME_ENABLE_ROBOTICS=OFF','-DNPLRUNTIME_ONNXRUNTIME=OFF','-DNPLRUNTIME_MUJOCO=OFF',
        '-DNPLRUNTIME_PHYSICS=ON','-DNPLRUNTIME_PHYSICS_BT=ON','-DNPLRUNTIME_PHYSICS_JOLT=ON',
        '-DNPLRUNTIME_AUDIO=ON','-DNPLRUNTIME_WEBVIEW=ON','-DNPLRUNTIME_BUILD_TESTS=ON'))
    # Use explicit targets. The default x64 ALL target deploys into a sibling checkout.
    $targets = @('WindowsApplication','ParaEngineClientApp','ParaApplyWaiter','ParaWebView','webview',
        'PhysicsBT','PhysicsJolt','cAudioEngine','libcurl','luajit20','ParaSqlite','FramePacingTest',
        'test_backend_fallback','test_d3d11_compat','test_d3d12_dynamic_buffer','test_runtime_capabilities',
        'test_windows_graphics_recovery','test_webview_compat','test_plugin_runtime','test_robotics_runtime',
        'test_world_perf_optimizations','test_async_device_work','test_windows_file_io',
        'test_windows_single_instance','test_windows_storage','test_active_app_count',
        'test_user_data_paths','test_windows_asset_cdn')
    Invoke-CheckedTool cmake (@('--build',$build,'--parallel',$Jobs,'--target') + $targets)
    $pattern = '^(frame_pacing_unit|rhi_backend_fallback_unit|d3d11_.*|runtime_capabilities_unit|' +
        'windows_(graphics_recovery|webview_compat|file_io|single_instance|storage|restricted_save|asset_cdn)_unit|' +
        'active_app_count_windows|windows_apply_waiter|user_data_paths_unit|plugin_runtime_unit|' +
        'robotics_runtime_unit|world_perf_optimizations_unit|async_device_work_unit)$'
    Invoke-CheckedTool ctest @('--test-dir',$build,'--no-tests=error','--output-on-failure','-R',$pattern)
    if ($CadCMake) {
        Invoke-CheckedTool $CadCMake (@('-S',"$root\NPLRuntime\Plugins\NplOce\Win64",'-B',"$build-cad") +
            $configure + @("-DLUA_LIB=$build\lib\lua.lib"))
        Invoke-CheckedTool $CadCMake @('--build',"$build-cad",'--target','nploce','--parallel',$Jobs)
    }
    # Never include a test executable or an old plugin left by a different configuration.
    $stage = (New-Item -ItemType Directory -Path "$out\stage\$(Get-Date -Format yyyyMMdd-HHmmss-fff)\$Arch").FullName
    $files = @('ParaEngineClient.exe','ParaEngineClient.dll','ParaApplyWaiter.exe','d3dcompiler_47.dll',
        'PhysicsBT.dll','PhysicsJolt.dll','cAudioEngine.dll','libcurl.dll','lua.dll','ParaSqlite.dll',
        'ParaWebView.dll','webview.exe')
    foreach ($file in $files) { Copy-Item -LiteralPath "$build\bin\$file" -Destination $stage }
    if ($CadCMake) {
        $plugins = $stage
        if ($Arch -eq 'x86') { $plugins = (New-Item -ItemType Directory -Path "$stage\plugins").FullName }
        Copy-Item -LiteralPath "$build-cad\nploce.dll" -Destination $plugins
    }
    Invoke-CheckedTool python @('-B',"$root\tests\windows\check_runtime_package.py",$stage,
        '--mode','release','--arch',$Arch,'--build-dir',$build,'--expect-toolset','v143','--check-win7-imports',
        '--expect-client-linker','14.44','--client-dll','on','--mujoco','off','--onnx','off','--physics','both')
    Write-Output "Verified native files in $stage"
} finally {
    foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key, $previous[$key]) }
}
