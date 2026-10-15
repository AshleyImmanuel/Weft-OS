# Zefite OS - Clean Build Directory Script
$ErrorActionPreference = "SilentlyContinue"

if (Test-Path "build") {
    Write-Host "Removing build/ directory..."
    Remove-Item -Recurse -Force "build"
}

if (Test-Path "dist") {
    Write-Host "Removing dist/ directory..."
    Remove-Item -Recurse -Force "dist"
}

Write-Host "Clean completed."
exit 0
