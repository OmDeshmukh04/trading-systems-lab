param([ValidateSet('debug', 'release')][string]$Preset = 'debug')
$ErrorActionPreference = 'Stop'
$projectRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Push-Location $projectRoot
try {
    $configure = @('--preset', $Preset)
    $ninja = Get-Command ninja -ErrorAction SilentlyContinue
    if ($null -eq $ninja) {
        $localNinja = Join-Path $projectRoot '.tools/bin/ninja.exe'
        if (-not (Test-Path -LiteralPath $localNinja)) {
            python -m pip install --target .tools ninja==1.13.2
            if ($LASTEXITCODE -ne 0) { throw 'Project-local Ninja installation failed' }
        }
        $configure += "-DCMAKE_MAKE_PROGRAM=$localNinja"
    }
    $compiler = Get-Command g++ -ErrorAction SilentlyContinue
    if ($null -ne $compiler -and -not $env:CXX) { $configure += "-DCMAKE_CXX_COMPILER=$($compiler.Source)" }
    cmake @configure
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
    cmake --build --preset $Preset --parallel 4
    if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
    ctest --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
} finally { Pop-Location }
