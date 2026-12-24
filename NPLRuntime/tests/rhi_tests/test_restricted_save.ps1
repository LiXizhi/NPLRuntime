# Run each phase in its own process so initial_path and the writable-root
# cache are evaluated exactly as they are on the next launch.
param([Parameter(Mandatory=$true)][string]$Executable)
$ErrorActionPreference = 'Stop'
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$fixture = Join-Path $temp ('NPL-Restricted-' + [guid]::NewGuid().ToString('N'))
$install = Join-Path $fixture 'Install Test'
$profiles = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'ParaEngine\Installs'
$ownedProfile = $null
$original = $null
function Get-FixtureAcl($Target = $install) {
    if ($PSVersionTable.PSVersion.Major -le 5) { return [IO.Directory]::GetAccessControl($Target) }
    return [IO.FileSystemAclExtensions]::GetAccessControl([IO.DirectoryInfo]::new($Target))
}
function Set-FixtureAcl($Access, $Target = $install) {
    if ($PSVersionTable.PSVersion.Major -le 5) { [IO.Directory]::SetAccessControl($Target, $Access) }
    else { [IO.FileSystemAclExtensions]::SetAccessControl([IO.DirectoryInfo]::new($Target), $Access) }
}
function Restore-FixtureAccess {
    $current = Get-FixtureAcl
    $current.RemoveAccessRuleSpecific($rule)
    Set-FixtureAcl $current
}
function Invoke-SavePhase([string]$Phase) {
    & $Executable $Phase
    if ($LASTEXITCODE -ne 0) {
        if ($ownedProfile) {
            $engineLog = Join-Path $ownedProfile 'log.txt'
            if (Test-Path -LiteralPath $engineLog) { Get-Content -LiteralPath $engineLog -Tail 14 | Out-Host }
        }
        throw "Save test $Phase exited $LASTEXITCODE"
    }
}
function Remove-OwnedFixture([string]$Candidate, [string]$Parent, [string]$Pattern) {
    if (!$Candidate -or !(Test-Path -LiteralPath $Candidate)) { return }
    $resolved = Get-Item -LiteralPath $Candidate -Force
    if (!$resolved.PSIsContainer -or $resolved.Name -notmatch $Pattern -or
        $resolved.Parent.FullName -ne ([IO.Path]::GetFullPath($Parent).TrimEnd('\')) -or
        ($resolved.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unexpected fixture location $Candidate"
    }
    Remove-Item -LiteralPath $resolved.FullName -Recurse -Force
}
New-Item -ItemType Directory -Path $fixture | Out-Null
try {
    $world = Join-Path $install 'worlds\Test'
    New-Item -ItemType Directory -Path (Join-Path $world 'blockWorld.lastsave') -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $world '.codeblock') -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $world 'www') -Force | Out-Null
    [IO.File]::WriteAllText((Join-Path $world '.codeblock\test.lua'), 'original')
    [IO.File]::WriteAllText((Join-Path $world 'www\camera.js'), 'original')
    New-Item -ItemType Directory -Path (Join-Path $install 'worlds\Deleted') | Out-Null
    [IO.File]::WriteAllText((Join-Path $install 'worlds\Deleted\tag.xml'), 'factory')
    New-Item -ItemType Directory -Path (Join-Path $install 'config') | Out-Null
    [IO.File]::WriteAllText((Join-Path $world 'history.txt'), 'old')
    [IO.File]::WriteAllText((Join-Path $world 'edit.txt'), 'abc')
    [IO.File]::WriteAllText((Join-Path $world 'blockWorld.lastsave\stale.raw'), 'stale')
    [IO.File]::WriteAllText((Join-Path $install 'config\config.txt'), 'installed')
    # Start outside the installation, as when Windows opens a URL from a browser.
    [IO.File]::WriteAllText((Join-Path $install 'ParaEngine.sig'), '')
    $probe = Join-Path $install 'startup.exe'
    Copy-Item -LiteralPath $Executable -Destination $probe
    $oldPath = $env:PATH
    Push-Location -LiteralPath $fixture
    try {
        $env:PATH = (Split-Path -Parent $Executable) + ';' + $oldPath
        & $probe '--find-install'
        if ($LASTEXITCODE -ne 0) { throw "Startup directory test exited $LASTEXITCODE" }
    } finally {
        $env:PATH = $oldPath
        Pop-Location
    }
    Push-Location -LiteralPath $install
    try {
        $id = (Invoke-SavePhase '--id') | Where-Object { $_ -match '^PROFILE=\d+$' }
        if (!$id -or $id -notmatch '^PROFILE=(\d+)$') { throw 'Invalid profile identifier' }
        $candidate = Join-Path $profiles $Matches[1]
        if (Test-Path -LiteralPath $candidate) { throw 'Profile already exists' }
        $ownedProfile = $candidate

        # Deny only this account and only under this new disposable directory.
        $original = $true
        $acl = Get-FixtureAcl
        $me = [Security.Principal.WindowsIdentity]::GetCurrent().User
        $rule = [Security.AccessControl.FileSystemAccessRule]::new($me, 'Write', 'ContainerInherit,ObjectInherit', 'None', 'Deny')
        $acl.AddAccessRule($rule)
        Set-FixtureAcl $acl
        Invoke-SavePhase '--save'
        # A user may be allowed to write a known name but denied a listing.
        # Scope the non-inheriting rule strictly to this fixture's staging folder.
        $staging = Join-Path $ownedProfile 'worlds\Test\blockWorld.lastsave'
        $denyList = [Security.AccessControl.FileSystemAccessRule]::new($me, 'ListDirectory', 'Deny')
        $stageAcl = Get-FixtureAcl $staging
        $stageAcl.AddAccessRule($denyList)
        Set-FixtureAcl $stageAcl $staging
        try {
            Invoke-SavePhase '--deny-list'
        } finally {
            $stageAcl.RemoveAccessRuleSpecific($denyList)
            Set-FixtureAcl $stageAcl $staging
        }
        # Interrupt with live changes and no normal shutdown, then recover in a fresh process.
        Invoke-SavePhase '--interrupt'
        Invoke-SavePhase '--recover'
        Invoke-SavePhase '--commit-exit'
        Invoke-SavePhase '--reload'
        Restore-FixtureAccess
        $original = $null
        Invoke-SavePhase '--restored'
    } finally {
        Pop-Location
        if ($original) { Restore-FixtureAccess }
    }
} finally {
    Remove-OwnedFixture $ownedProfile $profiles '^\d+$'
    Remove-OwnedFixture $fixture $temp '^NPL-Restricted-[a-f0-9]{32}$'
}
