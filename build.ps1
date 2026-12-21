[CmdletBinding()]
param(
    [string]$OutputDirectory = "build"
)

$ErrorActionPreference = "Stop"

$ProjectRoot = $PSScriptRoot
$BuildDirectory = Join-Path $ProjectRoot $OutputDirectory
$SourceFile = Join-Path $ProjectRoot "src\empty_folder_deleter.cpp"
$Executable = Join-Path $BuildDirectory "empty_folder_deleter.exe"

New-Item -ItemType Directory -Force -Path $BuildDirectory | Out-Null

$Compiler = Get-Command g++ -ErrorAction Stop

Write-Host "Compiling $SourceFile"
& $Compiler.Source `
    -std=c++17 `
    -O2 `
    -Wall `
    -Wextra `
    -Wpedantic `
    -static `
    -static-libgcc `
    -static-libstdc++ `
    $SourceFile `
    -o $Executable `
    -lshell32

if ($LASTEXITCODE -ne 0) {
    throw "Compilation failed with exit code $LASTEXITCODE."
}

Write-Host "Build succeeded: $Executable"
