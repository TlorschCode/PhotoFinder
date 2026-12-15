Import-Module "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath "C:\Program Files\Microsoft Visual Studio\2022\Community" -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64"

$ErrorActionPreference = 'Stop'

$repositoryRoot = $PSScriptRoot
$cmake = 'C:\Winlibs\mingw64\bin\cmake.exe'
$cudaRoot = $env:CUDA_PATH

$clCompiler = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $clCompiler) {
    throw 'Run this script from Developer PowerShell for Visual Studio 2022 so cl.exe is available.'
}

if (($env:VSCMD_ARG_TGT_ARCH -and $env:VSCMD_ARG_TGT_ARCH -notin @('x64', 'amd64')) -or
    $clCompiler.Source -match '\\(?:Hostx86|Hostx64)\\x86\\cl\.exe$') {
    throw 'This shell targets x86. Open an x64 Developer PowerShell for Visual Studio 2022, then run this script again.'
}

if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) {
    throw 'Ninja is not on PATH. Install Ninja or add its location to PATH, then run this script again.'
}

if (-not (Test-Path $cmake)) {
    throw "CMake 4.2.1 was not found at '$cmake'. Update the CMake path in build.ps1."
}

$cmakeVersionLine = & $cmake --version | Select-Object -First 1
if ($cmakeVersionLine -notmatch '(\d+\.\d+\.\d+)') {
    throw "Could not determine the CMake version from '$cmakeVersionLine'."
}

if ([version]$Matches[1] -lt [version]'4.2.1') {
    throw "CMake 4.2.1 or newer is required; found $($Matches[1])."
}

if ([string]::IsNullOrWhiteSpace($cudaRoot) -or -not (Test-Path $cudaRoot)) {
    $cudaRoot = 'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.2'
}

$cudaCompiler = Join-Path $cudaRoot 'bin\nvcc.exe'
$cudaRuntime = Join-Path $cudaRoot 'lib\x64\cudart.lib'
if (-not (Test-Path $cudaCompiler) -or -not (Test-Path $cudaRuntime)) {
    throw "CUDA toolkit at '$cudaRoot' must contain bin\nvcc.exe and lib\x64\cudart.lib."
}

$buildDirectory = Join-Path $repositoryRoot 'out\build\windows-msvc-x64-clangd'
$configureArguments = @(
    '--fresh',
    '-S', $repositoryRoot,
    '-B', $buildDirectory,
    '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE:STRING=Debug',
    '-DCMAKE_EXPORT_COMPILE_COMMANDS:BOOL=ON',
    "-DCUDA_TOOLKIT_ROOT_DIR:PATH=$cudaRoot",
    "-DCUDAToolkit_ROOT:PATH=$cudaRoot",
    "-DCMAKE_CUDA_COMPILER:FILEPATH=$cudaCompiler"
)

& $cmake @configureArguments
if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed with exit code $LASTEXITCODE."
}

$compileCommands = Join-Path $buildDirectory 'compile_commands.json'
if (-not (Test-Path $compileCommands)) {
    throw "CMake configured successfully but did not generate '$compileCommands'."
}

Write-Host "Compilation database generated: $compileCommands"
