$ErrorActionPreference = "Stop"

$configPath = Join-Path $PSScriptRoot "config\configs.yaml"
$text = Get-Content -LiteralPath $configPath -Raw -Encoding UTF8
$text = $text -replace "WEIGHT:\s*['""][^'""]+['""]", "WEIGHT: '../Fisheries/cloud_adapter/models/fish3_se_best.pt'"
Set-Content -LiteralPath $configPath -Value $text -Encoding UTF8

Write-Host "code24_yolov8 MODEL.WEIGHT -> fish3_se_best.pt"
