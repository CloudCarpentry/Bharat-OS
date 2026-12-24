#Requires -Version 5.1
<#
.SYNOPSIS
  Prepare a native Windows host for Bharat-OS.
.DESCRIPTION
  Package names come from toolchains.yaml; doctor.py decides whether it worked.
  For the Linux workflow, run tools/environment/setup.sh inside WSL2 instead.
.EXAMPLE
  .\tools\environment\setup.ps1 -Profiles build,qemu -DryRun
#>
param(
    [string[]]$Profiles = @(),
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$doctor = Join-Path $PSScriptRoot 'doctor.py'

function Invoke-Step([string]$Exe, [string[]]$Arguments) {
    Write-Host "+ $Exe $($Arguments -join ' ')"
    if (-not $DryRun) { & $Exe @Arguments }
}

function Add-ToSessionPath([string]$Directory) {
    if ((Test-Path $Directory) -and (($env:PATH -split ';') -notcontains $Directory)) {
        $env:PATH = "$Directory;$env:PATH"
        Write-Host "Added to PATH for this session only: $Directory"
    }
}

function Install-WingetPackage([string]$Id) {
    # winget exits non-zero when a package is already installed, so doctor.py
    # gives the verdict instead of this exit code.
    Invoke-Step 'winget' @('install', '-e', '--id', $Id, '--accept-source-agreements', '--accept-package-agreements')
}

if (-not $DryRun -and -not (Get-Command winget -ErrorAction SilentlyContinue)) {
    Write-Host '[BLOCKED] winget was not found. Install "App Installer" from the Microsoft Store.'
    exit 1
}
if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
    Install-WingetPackage 'Python.Python.3.12'
    Write-Host '[BLOCKED] Open a new terminal so that python is on PATH, then run this script again.'
    exit 1
}

& python -c 'import yaml' 2>$null
if ($LASTEXITCODE -ne 0) {
    Invoke-Step 'python' @('-m', 'pip', 'install', '--quiet', 'pyyaml')
    if ($DryRun) { Write-Host '(dry run: PyYAML is needed to list the remaining packages)'; exit 0 }
}

$profileArgs = @()
foreach ($name in $Profiles) { $profileArgs += @('--profile', $name) }

$wingetIds = @(& python $doctor @profileArgs --list-packages winget)
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$pipNames = @(& python $doctor @profileArgs --list-packages pip)
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

foreach ($id in ($wingetIds | Where-Object { $_ -and $_ -notlike 'Python.*' })) { Install-WingetPackage $id }
$pipNames = @($pipNames | Where-Object { $_ })
if ($pipNames.Count) { Invoke-Step 'python' (@('-m', 'pip', 'install', '--quiet') + $pipNames) }
if ($DryRun) { exit 0 }

# The LLVM and QEMU installers do not add themselves to PATH.
$env:PATH = [Environment]::GetEnvironmentVariable('PATH', 'Machine') + ';' +
    [Environment]::GetEnvironmentVariable('PATH', 'User') + ';' + $env:PATH
Add-ToSessionPath (Join-Path $env:ProgramFiles 'LLVM\bin')
Add-ToSessionPath (Join-Path $env:ProgramFiles 'qemu')

& python $doctor @profileArgs
exit $LASTEXITCODE
