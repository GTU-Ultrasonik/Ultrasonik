# Launch M5 Studio after building the studio target with Ninja.
[CmdletBinding()]
param([string]$BuildDir, [switch]$NoBrowser)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\..')).Path
$build = if ($BuildDir) { (Resolve-Path -LiteralPath $BuildDir).Path }
         else { Join-Path $root 'build' }
$exe = Join-Path $build 'modules\m5-gateway-dashboard-game\dev_stack.exe'
$site = Join-Path $build 'web'
$url = 'http://127.0.0.1:8080/'

if (!(Test-Path -LiteralPath $exe) -or !(Test-Path -LiteralPath "$site\studio.wasm") -or !(Test-Path -LiteralPath "$site\twin\twin.wasm")) {
    throw 'Run cmake --build build --target studio from the repository root first.'
}
$listener = Get-NetTCPConnection -LocalPort 8080 -State Listen -ErrorAction SilentlyContinue
if ($listener -and (@($listener).Count -ne 1 -or (Get-Process -Id $listener.OwningProcess).Path -ne $exe)) {
    throw 'Another application is using port 8080.'
}
if (!$listener) {
    $server = Start-Process -FilePath $exe -WorkingDirectory $build -WindowStyle Hidden -PassThru `
        -ArgumentList '--http-port 8080 --zone-demo --no-log' `
        -RedirectStandardOutput (Join-Path $build 'server.log') -RedirectStandardError (Join-Path $build 'server.err')
    if ($server.WaitForExit(600)) { throw 'Startup failed. See server.err in the build folder.' }
}
if ((Invoke-WebRequest -UseBasicParsing -Uri $url -TimeoutSec 4).Content -notmatch 'M5 Studio') {
    throw 'Unexpected page at the Studio address.'
}
if (!$NoBrowser) { Start-Process $url }
Write-Output $url
