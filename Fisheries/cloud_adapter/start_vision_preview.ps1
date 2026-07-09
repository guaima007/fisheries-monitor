param(
    [int]$WsPort = 8766,
    [int]$HttpPort = 8888,
    [ValidateSet("off", "rules", "yolo")]
    [string]$AiBackend = "rules",
    [int]$AiEvery = 3,
    [int]$JpegQuality = 82,
    [string]$SaveDir = "",
    [int]$SaveEvery = 0,
    [switch]$SaveFlat,
    [ValidateSet("normal", "turbid", "residual_feed", "floating_fish", "glare", "fish3", "fish_black", "fish_red_white", "fish_yellow", "unlabeled")]
    [string]$Label = "unlabeled",
    [string]$YoloModel = ".\models\fish3_best.pt",
    [int]$YoloImgsz = 416,
    [double]$YoloConf = 0.45,
    [switch]$MqttDisable,
    [switch]$NoBrowser
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location -LiteralPath $ScriptDir

chcp 65001 > $null
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new()
$OutputEncoding = [System.Text.UTF8Encoding]::new()
$env:PYTHONUTF8 = "1"
$env:PYTHONIOENCODING = "utf-8"

$python = "python"
$venvPython = Join-Path $ScriptDir ".venv\Scripts\python.exe"
if (Test-Path -LiteralPath $venvPython) {
    $python = $venvPython
}

$argsList = @(
    ".\vision_stream_server.py",
    "--ws-host", "0.0.0.0",
    "--ws-port", "$WsPort",
    "--http-host", "0.0.0.0",
    "--http-port", "$HttpPort",
    "--ai-backend", $AiBackend,
    "--ai-every", "$AiEvery",
    "--jpeg-quality", "$JpegQuality"
)

if ($SaveDir -ne "") {
    $argsList += @("--save-dir", $SaveDir, "--save-every", "$SaveEvery", "--label", $Label)
    if ($SaveFlat) {
        $argsList += @("--save-flat")
    }
}

if ($AiBackend -eq "yolo") {
    $argsList += @("--yolo-model", $YoloModel, "--yolo-imgsz", "$YoloImgsz", "--yolo-conf", "$YoloConf")
}

if ($MqttDisable) {
    $argsList += @("--mqtt-disable")
}

$previewUrl = "http://127.0.0.1:$HttpPort/"
$espUri = "ws://<PC_IP>:$WsPort/video"

Write-Host "Starting Fisheries Edge Vision preview..."
Write-Host "Preview URL : $previewUrl"
Write-Host "ESP32 URI   : $espUri"
Write-Host "AI backend  : $AiBackend"

if (-not $NoBrowser) {
    Start-Process $previewUrl | Out-Null
}

& $python @argsList
