# RelayHub installer for Windows + Docker Desktop.   .\install.ps1   or   .\install.ps1 -Https
param([switch]$Https)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
docker compose version | Out-Null
if (-not (Test-Path .env)) { Copy-Item .env.example .env; Write-Host "Created .env" }
function Get-V($k) { $l = Select-String -Path .env -Pattern "^$k=" | Select-Object -First 1; if ($l) { $l.Line.Substring($k.Length + 1) } else { "" } }
function Set-V($k, $v) { $c = Get-Content .env; if ($c -match "^$k=") { $c = $c -replace "^$k=.*", "$k=$v" } else { $c += "$k=$v" }; Set-Content .env $c -Encoding utf8 }
function New-Secret($n) { -join ((48..57) + (65..90) + (97..122) | Get-Random -Count $n | ForEach-Object { [char]$_ }) }
if (-not (Get-V SESSION_SECRET)) { Set-V SESSION_SECRET (New-Secret 60) }
if (-not (Get-V ADMIN_INITIAL_PASSWORD)) { $p = New-Secret 16; Set-V ADMIN_INITIAL_PASSWORD $p; Write-Host "Generated admin password: $p" }
foreach ($k in "EMQX_API_KEY", "EMQX_API_SECRET", "MQTT_PASSWORD") { if (-not (Get-V $k)) { Set-V $k (Read-Host "$k") } }
if ($Https) {
  if (-not (Get-V RELAYHUB_DOMAIN)) { Set-V RELAYHUB_DOMAIN (Read-Host "Domain") }
  Set-V SECURE_COOKIES true
  docker compose --profile https up -d --build
} else { docker compose up -d --build }
docker compose ps
Write-Host "RelayHub: http://localhost:$(Get-V RELAYHUB_PORT)"
