# Uruchamia generator.html w Edge (headless), zapisuje pliki SVG i strefy.csv obok skryptu
# i wypisuje raport kontroli wymiarow.
param([string]$Edge = 'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe')
$dir = $PSScriptRoot
$tmp = Join-Path $env:TEMP ('seqh7ux_' + $PID)
$uri = ([Uri](Join-Path $dir 'generator.html')).AbsoluteUri
Start-Process $Edge -Wait -RedirectStandardOutput "$tmp.txt" -ArgumentList '--headless', '--disable-gpu', "--user-data-dir=`"$tmp`"", '--dump-dom', $uri
$dom = [IO.File]::ReadAllText("$tmp.txt")
$m = [regex]::Match($dom, '@@([A-Za-z0-9+/=]+)@@')
if (-not $m.Success) { throw 'Generator nie zwrocil danych' }
$utf8 = New-Object Text.UTF8Encoding $false
$j = $utf8.GetString([Convert]::FromBase64String($m.Groups[1].Value)) | ConvertFrom-Json
$csv = @('ekran;strefa;x;y;w;h;dotyk;opis')
foreach ($s in $j.s) {
  [IO.File]::WriteAllText((Join-Path $dir ($s.id + '.svg')), $s.svg, $utf8)
  $csv += $s.csv
}
[IO.File]::WriteAllText((Join-Path $dir 'strefy.csv'), ($csv -join "`n"), (New-Object Text.UTF8Encoding $true))
$j.rep
$j.pal
