# Builds the Phase 0 package: two binaries, the manifest, the tiles, an MSIX, and
# (unless -NoSign) a self-signed dev certificate for it.
#
# No MSBuild and no UWP workload: cl/link drive the build, MakeAppx packs it. That
# keeps the gate reproducible on a machine with only the Windows SDK and the C++
# build tools.
#
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [string]$Version = "0.2.1.0",
    [string]$Publisher = "CN=PvZ2ReflourishedPhase0",
    [string]$OutDir = "",
    # The build-time translation of the guest (tools/snxtl's output). Staged as
    # pvz2_native.dll so the app can prove the loader accepts it inside the package.
    [string]$AotDll = "",
    # A translated guest of arithmetic only, staged as snx_probe.dll: loaded and then run.
    [string]$AotExecDll = "",
    # The guest's memory image for that probe (tools/elf-image.py's output), staged as
    # snx_probe.img. Without it the probe's memory cases are skipped.
    [string]$GuestImage = "",
    # The real guest's memory image (scripts\build-guest.ps1's output), staged as
    # pvz2_guest.img beside the translated image -AotDll puts in the package.
    [string]$RealGuestImage = "",
    # Optional source directory from Darwin's fetch-zlib.sh, e.g. zdeps\zlib-1.3.1.
    [string]$ZlibSource = "",
    [switch]$NoSign,
    [switch]$Timestamp
)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..")
$app = Join-Path $root "xbox\app\phase0"
if (-not $OutDir) { $OutDir = Join-Path $root "out" }
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
$stage = Join-Path $OutDir "stage"
$obj = Join-Path $OutDir "obj"

Write-Host "== locating toolchain =="
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install the Visual Studio C++ build tools." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "No Visual Studio install with the x64 C++ tools." }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) { throw "vcvarsall.bat missing under $vs" }
# The Store/UWP CRT, the configuration the known-good Xbox probe uses: a UWP app
# links the CRT dynamically (/MD) against Microsoft.VCLibs, never statically.

$sdkBin = Get-ChildItem (Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\bin") -Directory |
    Where-Object { $_.Name -match '^10\.0\.\d+\.0$' } |
    Sort-Object { [version]($_.Name -replace '^10\.0\.', '') } -Descending |
    Where-Object { Test-Path (Join-Path $_.FullName "x64\makeappx.exe") } |
    Select-Object -First 1
if (-not $sdkBin) { throw "No Windows 10 SDK with makeappx.exe." }
$makeappx = Join-Path $sdkBin.FullName "x64\makeappx.exe"
$signtool = Join-Path $sdkBin.FullName "x64\signtool.exe"
Write-Host "   VS     : $vs"
Write-Host "   SDK bin: $($sdkBin.FullName)"

Write-Host "== staging =="
foreach ($d in @($stage, $obj)) {
    if (Test-Path $d) { Remove-Item $d -Recurse -Force }
    New-Item -ItemType Directory -Path $d | Out-Null
}
New-Item -ItemType Directory -Path (Join-Path $stage "Assets") | Out-Null

$exeName = "PvZ2Reflourished.Phase0.exe"

# Tiles: drawn here so the repo carries no binary art.
Write-Host "   generating tile images"
Add-Type -AssemblyName System.Drawing
function New-Tile([string]$path, [int]$w, [int]$h, [string]$label) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.Clear([System.Drawing.Color]::FromArgb(11, 20, 11))
    $font = New-Object System.Drawing.Font "Segoe UI", ([math]::Max(10, [int]($h * 0.16))), ([System.Drawing.FontStyle]::Bold)
    $brush = [System.Drawing.Brushes]::White
    $sf = New-Object System.Drawing.StringFormat
    $sf.Alignment = [System.Drawing.StringAlignment]::Center
    $sf.LineAlignment = [System.Drawing.StringAlignment]::Center
    $rect = New-Object System.Drawing.RectangleF 0, 0, $w, $h
    $g.DrawString($label, $font, $brush, $rect, $sf)
    $g.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
New-Tile (Join-Path $stage "Assets\StoreLogo.png") 50 50 "P0"
New-Tile (Join-Path $stage "Assets\Square44x44Logo.png") 44 44 "P0"
New-Tile (Join-Path $stage "Assets\Square150x150Logo.png") 150 150 "PHASE 0"
New-Tile (Join-Path $stage "Assets\Wide310x150Logo.png") 310 150 "PvZ2 Phase 0"

# Manifest with this build's identity.
$manifest = Get-Content (Join-Path $app "Package.appxmanifest") -Raw
$manifest = $manifest.Replace("__PUBLISHER__", $Publisher).
                      Replace("__VERSION__", $Version).
                      Replace("__EXE__", $exeName)
Set-Content -Path (Join-Path $stage "AppxManifest.xml") -Value $manifest -Encoding UTF8

Write-Host "== compiling =="
# The working copy may live under a non-ASCII path ("Área de Trabalho"), and a
# .cmd file is read with the console code page. So the batch only ever spells
# relative, ASCII paths, and changes into its own folder at run time.
$rel = "..\xbox\app\phase0"
$zlibFlags = ""
$zlibObject = ""
$zlibCompile = ""
if ($ZlibSource) {
    $zlibDir = New-Item -ItemType Directory -Path (Join-Path $obj "zlib")
    foreach ($file in @("zutil.c", "zutil.h", "zlib.h", "zconf.h")) {
        Copy-Item -LiteralPath (Join-Path $ZlibSource $file) -Destination $zlibDir.FullName
    }
    $zlibFlags = "/DPVZ2_GUEST_ZLIB /DZ_SOLO /Iobj\zlib"
    $zlibObject = "obj\zutil.obj"
    $zlibCompile = "cl /nologo /c /MD /O2 /W3 /DZ_SOLO /DWINAPI_FAMILY=WINAPI_FAMILY_APP /Fo$zlibObject obj\zlib\zutil.c`r`nif errorlevel 1 exit /b 1"
}

$cmd = @"
@echo off
setlocal
call "$vcvars" x64 store 10.0.26100.0 >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if errorlevel 1 exit /b 1
$zlibCompile
cl /nologo /c /std:c++17 /EHsc /MD /O2 /W3 /permissive- /DWINAPI_FAMILY=WINAPI_FAMILY_APP /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 $zlibFlags /Foobj\ /Fdobj\phase0.pdb $rel\main.cpp $rel\platform.cpp $rel\render.cpp $rel\net.cpp $rel\guest.cpp $rel\fulltrust_stub.cpp
if errorlevel 1 exit /b 1
link /nologo /OUT:stage\$exeName /SUBSYSTEM:WINDOWS /APPCONTAINER /ENTRY:wWinMainCRTStartup /PDB:obj\phase0-link.pdb /IMPLIB:obj\phase0.lib obj\main.obj obj\platform.obj obj\render.obj obj\net.obj obj\guest.obj obj\fulltrust_stub.obj $zlibObject WindowsApp.lib d3d11.lib ws2_32.lib
if errorlevel 1 exit /b 1
cl /nologo /c /std:c++17 /EHsc /MD /O2 /W3 /permissive- /DWINAPI_FAMILY=WINAPI_FAMILY_APP /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /Foobj\probe\ /Fdobj\probe.pdb $rel\probe\phase0_probe.cpp
if errorlevel 1 exit /b 1
link /nologo /DLL /OUT:stage\phase0_probe.dll /IMPLIB:obj\probe\phase0_probe.lib /PDB:obj\probe\phase0_probe.pdb obj\probe\phase0_probe.obj WindowsApp.lib
if errorlevel 1 exit /b 1
rem The guest image. A stand-in today; the build-time translation replaces it.
cl /nologo /c /std:c++17 /EHsc /MD /O2 /W3 /permissive- /DWINAPI_FAMILY=WINAPI_FAMILY_APP /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /Foobj\guest\ /Fdobj\guest.pdb ..\xbox\guest\guest_stub.cpp
if errorlevel 1 exit /b 1
link /nologo /DLL /OUT:stage\pvz2_guest.dll /IMPLIB:obj\guest\pvz2_guest.lib /PDB:obj\guest\pvz2_guest.pdb obj\guest\guest_stub.obj WindowsApp.lib
if errorlevel 1 exit /b 1
exit /b 0
"@
$cmdPath = Join-Path $OutDir "build.cmd"
New-Item -ItemType Directory -Path (Join-Path $obj "probe") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $obj "guest") -Force | Out-Null
Set-Content -Path $cmdPath -Value $cmd -Encoding ASCII
& cmd.exe /c "`"$cmdPath`""
if ($LASTEXITCODE -ne 0) { throw "compile/link failed (exit $LASTEXITCODE); see $cmdPath" }

# The translated image, when one was given. It is not built here: it comes from the
# translator, which needs a different compiler and a different repository.
if ($AotDll) {
    if (-not (Test-Path $AotDll)) { throw "no translated image at $AotDll" }
    $sizeMB = [math]::Round((Get-Item $AotDll).Length / 1MB, 1)
    Copy-Item $AotDll (Join-Path $stage "pvz2_native.dll") -Force
    Write-Host "   aot   : pvz2_native.dll ($sizeMB MB)"
}
if ($AotExecDll) {
    if (-not (Test-Path $AotExecDll)) { throw "no probe image at $AotExecDll" }
    $sizeKB = [math]::Round((Get-Item $AotExecDll).Length / 1KB, 0)
    Copy-Item $AotExecDll (Join-Path $stage "snx_probe.dll") -Force
    Write-Host "   exec  : snx_probe.dll ($sizeKB KB)"

    # The probe's memory image lives beside its DLL: same build, same layout.
    if (-not $GuestImage) {
        $sibling = Join-Path (Split-Path -Parent $AotExecDll) "snx_probe.img"
        if (Test-Path $sibling) { $GuestImage = $sibling }
    }
}
if ($AotExecDll -and -not $GuestImage) {
    Write-Warning "no -GuestImage: the probe's memory cases will be skipped on the console"
}
if ($GuestImage) {
    if (-not (Test-Path $GuestImage)) { throw "no guest image at $GuestImage" }
    $sizeKB = [math]::Round((Get-Item $GuestImage).Length / 1KB, 0)
    Copy-Item $GuestImage (Join-Path $stage "snx_probe.img") -Force
    Write-Host "   gm    : snx_probe.img ($sizeKB KB)"
}
if ($RealGuestImage) {
    if (-not (Test-Path $RealGuestImage)) { throw "no real guest image at $RealGuestImage" }
    $sizeMB = [math]::Round((Get-Item $RealGuestImage).Length / 1MB, 1)
    Copy-Item $RealGuestImage (Join-Path $stage "pvz2_guest.img") -Force
    Write-Host "   rgi   : pvz2_guest.img ($sizeMB MB)"
}

# The probe's object files must not reach the exe's link line.
Write-Host "== packaging =="
$msix = Join-Path $OutDir "PvZ2Reflourished.Phase0_${Version}_x64.appx"
& $makeappx pack /d $stage /p $msix /o /h SHA256 | Out-Host
if ($LASTEXITCODE -ne 0) { throw "makeappx failed" }

if (-not $NoSign) {
    Write-Host "== signing =="
    $cert = Get-ChildItem Cert:\CurrentUser\My |
        Where-Object { $_.Subject -eq $Publisher -and $_.NotAfter -gt (Get-Date).AddDays(30) -and $_.HasPrivateKey } |
        Select-Object -First 1
    if (-not $cert) {
        Write-Host "   creating a self-signed dev certificate for $Publisher"
        $cert = New-SelfSignedCertificate -Type Custom -Subject $Publisher -KeyUsage DigitalSignature `
            -FriendlyName "PvZ2 Reflourished Phase 0 (dev)" -CertStoreLocation "Cert:\CurrentUser\My" `
            -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3")
    }
    $cer = Join-Path $OutDir "PvZ2Reflourished.Phase0.cer"
    $pfx = Join-Path $OutDir "PvZ2Reflourished.Phase0.pfx"
    $pfxPassword = "phase0"
    Export-Certificate -Cert $cert -FilePath $cer -Force | Out-Null
    Export-PfxCertificate -Cert $cert -FilePath $pfx `
        -Password (ConvertTo-SecureString -String $pfxPassword -Force -AsPlainText) -Force | Out-Null

    $signArgs = @("sign", "/fd", "SHA256", "/f", $pfx, "/p", $pfxPassword)
    if ($Timestamp) { $signArgs += @("/tr", "http://timestamp.digicert.com", "/td", "SHA256") }
    $signArgs += $msix
    & $signtool @signArgs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "signtool failed" }
    Write-Host "   certificate for the console: $cer"
}

Write-Host ""
Write-Host "package : $msix"
Write-Host "cert    : $(Join-Path $OutDir 'PvZ2Reflourished.Phase0.cer')  (install on the console)"
Write-Host "deploy  : scripts\deploy.ps1 -ConsoleIp <ip> -User <user> -Password <pass> -Package `"$msix`""










