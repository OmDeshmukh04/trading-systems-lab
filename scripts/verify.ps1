[CmdletBinding()]
param([switch]$SkipBuild)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$previousIntegration = $env:QUANT_LAB_INTEGRATION
Push-Location $root
try {
    foreach ($preset in @('debug', 'release')) {
        if ($SkipBuild) {
            ctest --preset $preset
            if ($LASTEXITCODE -ne 0) { throw "$preset CTest failed" }
        } else { & ./scripts/build.ps1 -Preset $preset }
    }
    $env:QUANT_LAB_INTEGRATION = '1'
    & ./.venv/Scripts/python.exe -m unittest discover -s tests -p 'test_*.py' -v
    if ($LASTEXITCODE -ne 0) { throw 'Python/API integration tests failed' }
    & ./.venv/Scripts/python.exe scripts/validate_reports.py build/debug/smoke/benchmark build/release/smoke/benchmark
    if ($LASTEXITCODE -ne 0) { throw 'Benchmark report validation failed' }
    npm test --prefix ui
    if ($LASTEXITCODE -ne 0) { throw 'UI tests failed' }
    npm run build --prefix ui
    if ($LASTEXITCODE -ne 0) { throw 'UI production build failed' }
    Write-Host 'Local verification passed. Linux sanitizers and browser QA are separate checks.'
} finally {
    $env:QUANT_LAB_INTEGRATION = $previousIntegration
    Pop-Location
}
