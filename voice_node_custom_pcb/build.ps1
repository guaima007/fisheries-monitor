# Build script — strips MSYSTEM to avoid ESP-IDF MSYS detection
$ErrorActionPreference = "Continue"

$env:MSYSTEM = $null
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue
Remove-Item Env:MSYS -ErrorAction SilentlyContinue

$IDF_PATH = "E:\esp\v6.0.1\esp-idf"
$PROJECT_DIR = "E:\software_prj\esp_prj\voice_node_custom_pcb"

& "$IDF_PATH\export.ps1"
Set-Location $PROJECT_DIR
idf.py build

Write-Host "EXIT_CODE=$LASTEXITCODE"
