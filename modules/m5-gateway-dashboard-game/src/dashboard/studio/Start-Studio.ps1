# Launch the separate M5 Studio demo after building the studio target with Ninja.
[CmdletBinding()]
param([string]$BuildDir, [switch]$NoBrowser)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\..')).Path
$build = if ($BuildDir) { (Resolve-Path -LiteralPath $BuildDir).Path }
         elseif (Test-Path -LiteralPath "$root\build\site\twin.wasm") { Join-Path $root 'build' }
         else { Join-Path $root 'build\m5-studio' }
$exe = Join-Path $build 'modules\m5-gateway-dashboard-game\dev_stack.exe'
$site = Join-Path $build 'site'
$url = 'http://127.0.0.1:8081/'

if (!(Test-Path -LiteralPath $exe) -or !(Test-Path -LiteralPath "$site\twin.wasm")) {
    throw 'Run cmake --build build --target studio from the repository root first.'
}
$listener = Get-NetTCPConnection -LocalPort 8081 -State Listen -ErrorAction SilentlyContinue
if ($listener -and (@($listener).Count -ne 1 -or (Get-Process -Id $listener.OwningProcess).Path -ne $exe)) {
    throw 'Another application is using port 8081.'
}
if (!$listener) {
    $server = Start-Process -FilePath $exe -WorkingDirectory $build -WindowStyle Hidden -PassThru `
        -ArgumentList '--http-port 8081 --zone-demo --web-dir site --no-log' `
        -RedirectStandardOutput (Join-Path $build 'server.log') -RedirectStandardError (Join-Path $build 'server.err')
    if ($server.WaitForExit(600)) { throw 'Startup failed. See build/m5-studio/server.err.' }
}
if ((Invoke-WebRequest -UseBasicParsing -Uri $url -TimeoutSec 4).Content -notmatch 'M5 Studio') {
    throw 'Unexpected page at the preview address.'
}
if (!$NoBrowser) { Start-Process $url }
Write-Output $url
