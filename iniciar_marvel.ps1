# iniciar_marvel.ps1 - liga tudo do Marvel ESP de uma vez:
#   1) esp_watch.ps1  (sobe o cheat com o jogo, derruba quando o jogo fecha)
#   2) keep_alive.ps1 (anti-AFK)
# so inicia o que ainda nao estiver rodando.

$ErrorActionPreference = 'SilentlyContinue'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Ensure-Child([string]$name, [string]$pattern) {
    $running = Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" |
        Where-Object { $_.CommandLine -like $pattern }
    if ($running) {
        Write-Host ("  [+] {0} ja esta rodando (pid {1})" -f $name, ($running | Select-Object -First 1).ProcessId)
        return
    }
    Start-Process -FilePath 'powershell.exe' -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden',
        '-File', (Join-Path $dir $name)
    ) -WindowStyle Hidden | Out-Null
    Start-Sleep -Milliseconds 700
    $again = Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" |
        Where-Object { $_.CommandLine -like $pattern }
    if ($again) { Write-Host ("  [+] {0} iniciado (pid {1})" -f $name, ($again | Select-Object -First 1).ProcessId) }
    else        { Write-Host ("  [!] {0} NAO iniciou" -f $name) }
}

Write-Host ''
Write-Host ' ===== MARVEL ESP - INICIO AUTOMATICO ====='
Write-Host ''

$stop = Join-Path $dir '.esp_watch_stop'
if (Test-Path -LiteralPath $stop) { Remove-Item -LiteralPath $stop -Force; Write-Host '  [*] .esp_watch_stop removido' }

Ensure-Child 'esp_watch.ps1'  '*esp_watch.ps1*'
Ensure-Child 'keep_alive.ps1' '*keep_alive.ps1*'

Write-Host ''
Write-Host ' --- status ---'
$g = Get-Process -Name 'Marvel-Win64-Shipping' -ErrorAction SilentlyContinue | Select-Object -First 1
$e = Get-Process -Name 'marvel-esp' -ErrorAction SilentlyContinue | Select-Object -First 1
Write-Host ("  jogo : {0}" -f $(if ($g) { "RODANDO pid=$($g.Id)" } else { 'fechado (o watcher vai subir o esp quando abrir)' }))
Write-Host ("  esp  : {0}" -f $(if ($e) { "RODANDO pid=$($e.Id)" } else { 'nao rodando' }))

$log = Join-Path $dir 'esp_watch.log'
if (Test-Path -LiteralPath $log) {
    Write-Host ' --- ultimas linhas do esp_watch.log ---'
    Get-Content -LiteralPath $log -Tail 5 | ForEach-Object { Write-Host "  $_" }
}
Write-Host ''
Write-Host '  Parar o watcher : New-Item .esp_watch_stop'
Write-Host '  Parar o anti-AFK: New-Item .keep_alive_stop'
Write-Host ''
