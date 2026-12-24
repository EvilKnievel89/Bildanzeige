# Bildanzeige -- Copyright (C) 2026 EvilKnievel89
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
# und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
# Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

# Erzeugt sämtliche Dateien in testdata neu.
#
#     tools\mktestdaten.ps1                 -- schreibt nach ..\testdata
#     tools\mktestdaten.ps1 -Ziel C:\tmp\td -- schreibt woanders hin
#
# Die C++-Erzeuger werden dafür nach %TEMP% übersetzt; im Arbeitsbaum bleibt
# nichts liegen. Alle fünf schreiben in das laufende Verzeichnis, deshalb wird
# es für den Aufruf umgesetzt und danach zurückgenommen.

param(
    [string]$Ziel = (Join-Path (Split-Path $PSScriptRoot -Parent) "testdata")
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path $Ziel)) { New-Item -ItemType Directory -Path $Ziel | Out-Null }
$Ziel = (Resolve-Path $Ziel).Path

# --- Übersetzer bereitstellen ---------------------------------------------
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "Weder cl.exe im Pfad noch vswhere.exe gefunden." }
    # -products *: ohne das übergeht vswhere die Build Tools und findet nur die
    # vollen Ausgaben von Visual Studio.
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw "Keine Visual-Studio-Installation mit C++-Werkzeugen gefunden." }
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat nicht gefunden unter $vs" }
    cmd /c "call `"$vcvars`" >nul 2>&1 && set" |
        ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] } }
    Write-Output "MSVC-Umgebung aus $vs übernommen."
}

$bau = Join-Path $env:TEMP "bildanzeige-testdaten"
if (Test-Path $bau) { Remove-Item $bau -Recurse -Force }
New-Item -ItemType Directory -Path $bau | Out-Null

$vorher = (Get-Location).Path
try {
    foreach ($quelle in "mkgif.cpp", "mkordner.cpp", "mkgrenzen.cpp", "mklangsam.cpp", "mktga.cpp") {
        $name = [System.IO.Path]::GetFileNameWithoutExtension($quelle)
        Write-Output ""
        Write-Output "== $quelle =="
        Set-Location $bau
        # /utf-8: die Quellen tragen Umlaute, auch in Ausgabetexten. Ohne den
        # Schalter liest MSVC sie in der alten Zeichentabelle.
        $log = & cl.exe /nologo /EHsc /std:c++20 /O2 /W3 /utf-8 `
                        (Join-Path $PSScriptRoot $quelle) `
                        /Fe:"$bau\$name.exe" `
                        ole32.lib windowscodecs.lib 2>&1
        if ($LASTEXITCODE -ne 0) { $log; throw "$quelle ließ sich nicht übersetzen" }
        Set-Location $Ziel
        & "$bau\$name.exe"
        if ($LASTEXITCODE -ne 0) { throw "$name.exe fehlgeschlagen" }
    }
}
finally {
    Set-Location $vorher
}

Write-Output ""
Write-Output "== mktiff.ps1 =="
& (Join-Path $PSScriptRoot "mktiff.ps1") -Ziel $Ziel

Write-Output ""
Write-Output "== mkgrund.ps1 =="
& (Join-Path $PSScriptRoot "mkgrund.ps1") -Ziel $Ziel

# Zwei Erzeuger legen mehr an, als in testdata gehört:
#
#   dreh2..5, dreh7, dreh8   alle acht EXIF-Orientierungen. Gebraucht werden
#                            dreh1 als Vergleichsstück und dreh6 als der Fall,
#                            der hochkant erscheinen muss.
#   gross_a.gif, gross_b.gif zwei 13,6-MB-GIFs beidseits der Zwischenspeicher-
#                            grenze (PLAN.md, Abschnitt 5). Sie gehören zu
#                            einer Speichermessung, nicht zur Anzeigeprüfung,
#                            und wären 40 MB im Arbeitsbaum.
#
# Wer sie braucht, ruft den jeweiligen Erzeuger einzeln auf.
$weg = @(2,3,4,5,7,8 | ForEach-Object { Join-Path $Ziel "dreh$_.jpg" }) +
       @("gross_a.gif", "gross_b.gif" | ForEach-Object { Join-Path $Ziel $_ })
$weg = $weg | Where-Object { Test-Path $_ }
if ($weg) {
    $weg | Remove-Item -Force
    Write-Output ""
    Write-Output ("Entfernt: {0}" -f (($weg | ForEach-Object { Split-Path $_ -Leaf }) -join ", "))
}

Remove-Item $bau -Recurse -Force

Write-Output ""
$dateien = Get-ChildItem $Ziel -Recurse -File
"{0} Dateien, {1:N2} MB in {2}" -f $dateien.Count, (($dateien | Measure-Object Length -Sum).Sum/1MB), $Ziel
