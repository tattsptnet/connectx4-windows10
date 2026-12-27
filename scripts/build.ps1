[CmdletBinding()]
param(
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '../build'),
    [string]$SdkRoot,
    [string]$WdkRoot,
    [string]$MsvcRoot
)

$ErrorActionPreference = 'Stop'
$kitVersion = '10.0.26100.0'
$packageVersion = '10.0.26100.6584'
$repository = Split-Path -Parent $PSScriptRoot
$source = Join-Path $repository 'src'
$build = [IO.Path]::GetFullPath($BuildDirectory)
$objects = Join-Path $build 'obj'
$package = Join-Path $build 'package'
$dependencies = Join-Path $build 'dependencies'
New-Item -ItemType Directory -Force $objects, $package, $dependencies | Out-Null

function Get-Kit([string]$Id) {
    $name = $Id.ToLowerInvariant()
    $destination = Join-Path $dependencies "$name.$packageVersion"
    if (-not (Test-Path (Join-Path $destination '.extracted'))) {
        $archive = Join-Path $dependencies "$name.$packageVersion.zip"
        $url = "https://api.nuget.org/v3-flatcontainer/$name/$packageVersion/$name.$packageVersion.nupkg"
        Invoke-WebRequest -Uri $url -OutFile $archive
        Expand-Archive -Path $archive -DestinationPath $destination -Force
        New-Item -ItemType File -Path (Join-Path $destination '.extracted') | Out-Null
    }
    return Join-Path $destination 'c'
}

function Invoke-Tool([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$(Split-Path -Leaf $Executable) exited with code $LASTEXITCODE."
    }
}

if (-not $SdkRoot) { $SdkRoot = Get-Kit 'Microsoft.Windows.SDK.CPP' }
if (-not $WdkRoot) { $WdkRoot = Get-Kit 'Microsoft.Windows.WDK.x64' }
if (-not $MsvcRoot) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vswhereOptions = @('-latest', '-products', '*', '-version', '[17.0,18.0)',
        '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath')
    $installation = & $vswhere @vswhereOptions
    if (-not $installation) { throw 'Visual Studio 2022 with MSVC x64 tools is required.' }
    $toolset = Get-ChildItem (Join-Path $installation 'VC/Tools/MSVC') -Directory |
        Where-Object { Test-Path (Join-Path $_.FullName 'bin/Hostx64/x64/cl.exe') } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $toolset) { throw 'The MSVC x64 compiler was not found.' }
    $MsvcRoot = $toolset.FullName
}

$tools = Join-Path $MsvcRoot 'bin/Hostx64/x64'
$compiler = Join-Path $tools 'cl.exe'
$linker = Join-Path $tools 'link.exe'

# The portable firmware and Ethernet tests run in user mode with the MSVC CRT.
$windowsKits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/Lib'
$testKit = Get-ChildItem $windowsKits -Directory |
    Where-Object {
        (Test-Path (Join-Path $_.FullName 'ucrt/x64/libucrt.lib')) -and
        (Test-Path (Join-Path $_.FullName 'um/x64/kernel32.lib'))
    } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $testKit) { throw 'Install an x64 Windows SDK with the Visual Studio C++ tools to run the tests.' }
$testCases = [ordered]@{
    test_command_queue = @('command_queue.c')
    test_issi = @('issi.c')
    test_hca = @('hca.c')
    test_ethernet = @('ethernet_ring.c', 'ethernet_objects.c', 'ethernet_port.c', 'hca.c')
}
$testOptions = @(
    '/nologo', '/TC', '/std:c11', '/MT', '/W4', '/WX', '/X', "/I$source",
    "/I$(Join-Path $MsvcRoot 'include')", "/I$(Join-Path $SdkRoot "Include/$kitVersion/ucrt")"
)
$testLibraries = @(
    '/link'
    "/LIBPATH:$(Join-Path $MsvcRoot 'lib/x64')"
    "/LIBPATH:$(Join-Path $testKit.FullName 'ucrt/x64')"
    "/LIBPATH:$(Join-Path $testKit.FullName 'um/x64')"
)
foreach ($test in $testCases.Keys) {
    $testDirectory = Join-Path $objects $test
    New-Item -ItemType Directory -Force $testDirectory | Out-Null
    $executable = Join-Path $testDirectory "$test.exe"
    $testSource = Join-Path $repository "tests/$test.c"
    $implementation = $testCases[$test] | ForEach-Object { Join-Path $source $_ }
    Push-Location $testDirectory
    try {
        Invoke-Tool $compiler ($testOptions + @("/Fe$executable", $testSource) + $implementation + $testLibraries)
        Invoke-Tool $executable @()
        Write-Host "Passed $test"
    } finally {
        Pop-Location
    }
}

$kitIncludes = @(
    (Join-Path $WdkRoot "Include/$kitVersion/km")
    (Join-Path $SdkRoot "Include/$kitVersion/shared")
    (Join-Path $SdkRoot "Include/$kitVersion/ucrt")
    (Join-Path $MsvcRoot 'include')
)
$compilerOptions = @(
    '/nologo', '/c', '/TC', '/std:c11', '/kernel', '/O2', '/GS', '/Z7', '/X',
    '/D_AMD64_', '/DAMD64', '/DNDIS684_MINIPORT', '/D_WIN32_WINNT=0x0A00',
    '/DNTDDI_VERSION=0x0A000008'
)
$compilerOptions += $kitIncludes | ForEach-Object { "/I$_" }
$objectFiles = foreach ($file in (Get-ChildItem $source -Filter '*.c' -File | Sort-Object Name)) {
    $object = Join-Path $objects "$($file.BaseName).obj"
    Invoke-Tool $compiler ($compilerOptions + @("/Fo$object", $file.FullName)) | Out-Host
    $object
}

$kernelLibraries = Join-Path $WdkRoot "Lib/$kitVersion/km/x64"
$sys = Join-Path $package 'ConnectX4.sys'
$symbols = Join-Path $package 'ConnectX4.pdb'
$linkerOptions = @(
    '/NOLOGO', '/KERNEL', '/DRIVER', '/MACHINE:X64', '/SUBSYSTEM:NATIVE',
    '/ENTRY:GsDriverEntry', '/NODEFAULTLIB', '/DEBUG:FULL', '/INCREMENTAL:NO',
    '/OPT:REF', '/OPT:ICF', '/PDBALTPATH:%_PDB%', "/PDB:$symbols", "/OUT:$sys",
    "/LIBPATH:$kernelLibraries", 'ntoskrnl.lib', 'ndis.lib', 'bufferoverflowfastfailk.lib'
)
Invoke-Tool $linker ($linkerOptions + $objectFiles)
Copy-Item (Join-Path $source 'ConnectX4.inf') $package -Force
$inf2cat = Join-Path $WdkRoot "bin/$kitVersion/x86/Inf2Cat.exe"
Invoke-Tool $inf2cat @("/driver:$package", '/os:10_VB_X64', '/uselocaltime')
Get-ChildItem $package -File | Get-FileHash -Algorithm SHA256 |
    ForEach-Object { "$($_.Hash.ToLowerInvariant())  $([IO.Path]::GetFileName($_.Path))" } |
    Set-Content (Join-Path $build 'SHA256SUMS.txt') -Encoding ascii
if ($env:GITHUB_SHA) {
    Set-Content (Join-Path $build 'source-commit.txt') $env:GITHUB_SHA -Encoding ascii
}
