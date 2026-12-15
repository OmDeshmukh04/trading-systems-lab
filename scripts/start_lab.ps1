[CmdletBinding()]
param(
    [ValidateRange(8765, 8785)][int]$Port = 8765
)

$ErrorActionPreference = 'Stop'
$projectRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$pythonPath = Join-Path $projectRoot '.venv/Scripts/python.exe'
$serverPath = Join-Path $PSScriptRoot 'server.py'
$reportPath = Join-Path $projectRoot 'reports'
if (-not (Test-Path -LiteralPath $pythonPath -PathType Leaf)) {
    throw 'Create the project .venv and install scripts/requirements.txt before launching.'
}
& $pythonPath -B -c 'import numpy'
if ($LASTEXITCODE -ne 0) { throw 'Install scripts/requirements.txt in the project .venv before launching.' }
[System.IO.Directory]::CreateDirectory($reportPath) | Out-Null

for ($candidatePort = $Port; $candidatePort -le 8785; $candidatePort++) {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $candidatePort)
    $listener.Server.ExclusiveAddressUse = $true
    try { $listener.Start() }
    catch [System.Net.Sockets.SocketException] { continue }
    finally { $listener.Stop() }

    $launchId = [Guid]::NewGuid().ToString('N')
    $stdoutPath = Join-Path $reportPath "serverstdout-$candidatePort-$launchId.log"
    $stderrPath = Join-Path $reportPath "serverstderr-$candidatePort-$launchId.log"
    # Start-Process joins ArgumentList on Windows; quote the trusted script path explicitly.
    $arguments = @('-B', '-u', ('"{0}"' -f $serverPath), '--port', $candidatePort.ToString())
    $serverProcess = Start-Process -FilePath $pythonPath -ArgumentList $arguments `
        -WorkingDirectory $projectRoot -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath
    $url = "http://127.0.0.1:$candidatePort"
    $started = $false
    for ($attempt = 0; $attempt -lt 40; $attempt++) {
        Start-Sleep -Milliseconds 150
        $serverProcess.Refresh()
        if ($serverProcess.HasExited) { break }
        try {
            $health = Invoke-RestMethod -Uri "$url/api/health" -TimeoutSec 1 -Proxy $null
            if ($health.version -eq '1.0.0') { $started = $true; break }
        } catch { }
    }
    if ($started) {
        $serverProcess.Refresh()
        if (-not $serverProcess.HasExited) {
            [PSCustomObject]@{
                URL = $url
                ProcessId = $serverProcess.Id
                Process = $serverProcess
                Stdout = $stdoutPath
                Stderr = $stderrPath
            }
            return
        }
    }
    if (-not $serverProcess.HasExited) {
        Stop-Process -Id $serverProcess.Id
        $serverProcess.WaitForExit()
    }
    $diagnostic = Get-Content -LiteralPath $stderrPath -Raw -ErrorAction SilentlyContinue
    if ($diagnostic -match 'Loopback port is unavailable') { continue }
    throw "Local API failed to start. Inspect $stderrPath"
}
throw 'No free loopback port was found in the requested range through 8785.'
