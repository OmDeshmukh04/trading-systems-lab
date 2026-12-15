[CmdletBinding()]
param([switch]$SkipInstall)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Push-Location $root
try {
    foreach ($command in @('python', 'npm', 'cmake', 'g++')) {
        if (-not (Get-Command $command -ErrorAction SilentlyContinue)) {
            throw "Missing prerequisite on PATH: $command. See README.md."
        }
    }
    if (-not (Test-Path -LiteralPath '.venv/Scripts/python.exe')) {
        python -m venv .venv
        if ($LASTEXITCODE -ne 0) { throw 'Python environment creation failed' }
    }
    if (-not $SkipInstall) {
        & ./.venv/Scripts/python.exe -m pip install --only-binary=:all: -r scripts/requirements.txt
        if ($LASTEXITCODE -ne 0) { throw 'Python dependency installation failed' }
        npm ci --prefix ui
        if ($LASTEXITCODE -ne 0) { throw 'UI dependency installation failed' }
    }
    & ./scripts/build.ps1 -Preset release
    npm run build --prefix ui
    if ($LASTEXITCODE -ne 0) { throw 'UI build failed' }
    Write-Host 'Setup complete. Launch with ./scripts/start_lab.ps1'
} finally { Pop-Location }
