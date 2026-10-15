# Zefite OS - Clean Build Directory Script
$ErrorActionPreference = "SilentlyContinue"

if (Test-Path "build") {
    Write-Host "Removing build/ directory..."
    Remove-Item -Recurse -Force "build"
    Write-Host "Clean completed."
} else {
    Write-Host "Build directory does not exist. Nothing to clean."
}
exit 0
