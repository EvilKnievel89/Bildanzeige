# Bildanzeige -- Copyright (C) 2026 EvilKnievel89
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
# und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
# Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

# Baut die Anwendung aus dem Stand, der gerade im Arbeitsbaum liegt.
#
#     .\bauen.ps1                        -- build\Release\Bildanzeige.exe
#     .\bauen.ps1 -Konfiguration Debug   -- build\Debug\Bildanzeige.exe
#     .\bauen.ps1 -Neu                   -- verwirft build und baut von vorn
#
# Eine Entwickler-Eingabeaufforderung braucht es nicht: die MSVC-Umgebung sucht
# das Skript selbst. Gebaut wird mit denselben Presets wie von Hand und auf
# GitHub.

param(
    [ValidateSet("Release", "Debug")]
    [string]$Konfiguration = "Release",
    [switch]$Neu
)

$ErrorActionPreference = "Stop"

# --- MSVC-Umgebung bereitstellen ------------------------------------------
# Auch wenn cl.exe schon da ist, muss es auf x64 zielen: die gewöhnliche
# Entwickler-Eingabeaufforderung richtet x86 ein.
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue) -or $env:VSCMD_ARG_TGT_ARCH -ne "x64") {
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

# CMake und Ninja bringt Visual Studio mit, wenn die CMake-Tools ausgewählt
# sind; sonst müssen sie im Pfad liegen.
foreach ($werkzeug in "cl", "cmake", "ninja") {
    if (-not (Get-Command "$werkzeug.exe" -ErrorAction SilentlyContinue)) {
        throw "$werkzeug.exe nicht gefunden."
    }
}

# --- Bauen ----------------------------------------------------------------
$bau = Join-Path $PSScriptRoot "build"
if ($Neu -and (Test-Path $bau)) { Remove-Item $bau -Recurse -Force }

# cmake sucht die CMakePresets.json im laufenden Verzeichnis.
Push-Location $PSScriptRoot
try {
    cmake --preset msvc-x64
    if ($LASTEXITCODE -ne 0) {
        throw "Konfigurieren fehlgeschlagen. Stammt build von einem anderen Compiler, hilft -Neu."
    }

    cmake --build --preset $Konfiguration.ToLower()
    if ($LASTEXITCODE -ne 0) { throw "Bauen fehlgeschlagen." }
}
finally {
    Pop-Location
}

$exe = Get-Item (Join-Path $bau "$Konfiguration\Bildanzeige.exe")
Write-Output ""
Write-Output ("Bildanzeige {0} ({1}), {2:N0} KB" -f $exe.VersionInfo.ProductVersion, $Konfiguration, ($exe.Length / 1KB))
Write-Output $exe.FullName
