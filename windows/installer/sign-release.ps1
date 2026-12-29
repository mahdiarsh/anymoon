<#
.SYNOPSIS
    Signs AnyMoon.exe and AnyMoon-Setup.exe with a Code Signing certificate (.pfx).
.DESCRIPTION
    Supports either:
      - Local certificate file: .\sign-release.ps1 -PfxPath "C:\certs\anymoon.pfx" -Password "..."
      - Environment variables (CI): WIN_CERT_PFX_BASE64 + WIN_CERT_PASSWORD
#>
param(
    [string]$PfxPath = "",
    [string]$Password = $env:WIN_CERT_PASSWORD,
    [string]$TimestampUrl = "http://timestamp.digicert.com",
    [string[]]$Files = @(
        "windows\.build-x64\AnyMoon.exe",
        "windows\.build-x64\AnyMoon-Setup.exe"
    )
)

$ErrorActionPreference = "Stop"

# Locate signtool.exe from Windows SDK
$signtool = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin" -Recurse -Filter "signtool.exe" -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match '\\x64\\' } |
    Sort-Object FullName -Descending |
    Select-Object -First 1 -ExpandProperty FullName

if (-not $signtool) {
    throw "signtool.exe not found. Install the Windows 10/11 SDK."
}

$tempPfx = $null
try {
    if (-not $PfxPath) {
        if (-not $env:WIN_CERT_PFX_BASE64) {
            Write-Host "No code signing certificate configured (skipping signing)."
            exit 0
        }
        $tempPfx = Join-Path ([IO.Path]::GetTempPath()) ("anymoon-" + [guid]::NewGuid().ToString("N") + ".pfx")
        [IO.File]::WriteAllBytes($tempPfx, [Convert]::FromBase64String($env:WIN_CERT_PFX_BASE64))
        $PfxPath = $tempPfx
    }

    if (-not (Test-Path -LiteralPath $PfxPath)) {
        throw "PFX certificate file not found: $PfxPath"
    }
    if (-not $Password) {
        throw "Certificate password is required (-Password or WIN_CERT_PASSWORD)."
    }

    foreach ($file in $Files) {
        if (-not (Test-Path -LiteralPath $file)) {
            Write-Warning "Skipping missing file: $file"
            continue
        }
        Write-Host "Signing $file ..."
        & $signtool sign /fd SHA256 /tr $TimestampUrl /td SHA256 /f $PfxPath /p $Password /d "AnyMoon Remote Desktop" /du "https://github.com/mahdiyar-shabpiray/anymoon" $file
        if ($LASTEXITCODE -ne 0) {
            throw "signtool failed for $file (exit $LASTEXITCODE)"
        }
        & $signtool verify /pa $file
        if ($LASTEXITCODE -ne 0) {
            throw "Signature verification failed for $file"
        }
        Write-Host "Verified signature: $file"
    }
} finally {
    if ($tempPfx -and (Test-Path -LiteralPath $tempPfx)) {
        Remove-Item -LiteralPath $tempPfx -Force -ErrorAction SilentlyContinue
    }
}
