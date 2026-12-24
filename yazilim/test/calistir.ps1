# Denetim mantigini bilgisayarda derler ve test eder. Kart gerekmez. g++ (MSYS2) ister.
# PowerShell 5.1 imzasiz UTF-8 dosyada Turkce harfleri bozar; bu yuzden burada ASCII kullanildi.
#   calistir.ps1          testler
#   calistir.ps1 -Sanal   arayuzu sanal kartla acar: http://127.0.0.1:8080
param([switch]$Sanal, [int]$Hiz = 1, [int]$Kapi = 8080)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path $here
$gpp = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $gpp) { $gpp = 'C:\msys64\ucrt64\bin\g++.exe' }
$env:PATH = (Split-Path $gpp) + ';' + $env:PATH
$out = Join-Path $env:TEMP 'batarya-test'
New-Item -ItemType Directory -Force $out | Out-Null
[Console]::OutputEncoding = [Text.Encoding]::UTF8

# Komutlari ayni anda calistirir, hepsi bitince ciktilarini sirayla yazar. Hatali komut sayisini dondurur.
function Invoke-Together($jobs) {
  $run = foreach ($j in $jobs) {
    $i = New-Object Diagnostics.ProcessStartInfo $j.exe, $j.args
    $i.UseShellExecute = $false; $i.RedirectStandardOutput = $true; $i.RedirectStandardError = $true; $i.CreateNoWindow = $true
    $i.StandardOutputEncoding = [Text.Encoding]::UTF8; $i.StandardErrorEncoding = [Text.Encoding]::UTF8
    $p = [Diagnostics.Process]::Start($i)
    @{ p = $p; o = $p.StandardOutput.ReadToEndAsync(); e = $p.StandardError.ReadToEndAsync() }
  }
  $bad = 0
  foreach ($r in $run) {
    $r.p.WaitForExit()
    $t = ($r.o.Result + $r.e.Result).TrimEnd()
    if ($t) { [Console]::Out.WriteLine($t) }
    if ($r.p.ExitCode -ne 0) { $bad++ }
  }
  $bad
}

$name = if ($Sanal) { 'sanal' } else { 'test' }
$src = @(Get-ChildItem (Join-Path $root 'lib\btc\*.cpp')) + @(Get-Item (Join-Path $here "$name.cpp"))
$objs = $src | ForEach-Object { Join-Path $out ($_.BaseName + '.o') }
$jobs = for ($k = 0; $k -lt $src.Count; $k++) {
  @{ exe = $gpp; args = "-std=gnu++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -c `"$($src[$k].FullName)`" -o `"$($objs[$k])`"" }
}
if (Invoke-Together $jobs) { exit 1 }
$exe = Join-Path $out "$name.exe"
& $gpp -static $objs -o $exe -lws2_32
if ($LASTEXITCODE -ne 0) { exit 1 }

if ($Sanal) {
  & $exe (Join-Path $out 'sanalveri') (Join-Path (Split-Path $root) 'arayuz\index.html') $Kapi $Hiz
  exit $LASTEXITCODE
}
$jobs = 0..10 | ForEach-Object { @{ exe = $exe; args = "`"$(Join-Path $out "veri$_")`" $_" } }
$bad = Invoke-Together $jobs
if ($bad) { Write-Output "$bad grupta hata var"; exit 1 }
Write-Output 'Tum testler gecti'
