param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("minimal", "camera", "stream", "jpeg-stable", "jpeg-voice", "jpeg-fast", "jpeg-turbo", "espdl-fish", "espdl-fish-safe", "espdl-fish-safe-invert")]
    [string]$Profile
)

$ErrorActionPreference = "Stop"

$ProjectRoot = Split-Path -Parent $PSScriptRoot
$Sdkconfig = Join-Path $ProjectRoot "sdkconfig"

if (-not (Test-Path -LiteralPath $Sdkconfig)) {
    throw "sdkconfig not found: $Sdkconfig"
}

function Set-KconfigBool {
    param(
        [string[]]$Lines,
        [string]$Name,
        [bool]$Enabled
    )

    $setLine = if ($Enabled) { "CONFIG_$Name=y" } else { "# CONFIG_$Name is not set" }
    $pattern = "^(# CONFIG_$([regex]::Escape($Name)) is not set|CONFIG_$([regex]::Escape($Name))=y)$"
    $found = $false
    $out = foreach ($line in $Lines) {
        if ($line -match $pattern) {
            $found = $true
            $setLine
        } else {
            $line
        }
    }
    if (-not $found) {
        $out += $setLine
    }
    return $out
}

function Set-KconfigValue {
    param(
        [string[]]$Lines,
        [string]$Name,
        [string]$Value
    )

    $setLine = "CONFIG_$Name=$Value"
    $pattern = "^(# CONFIG_$([regex]::Escape($Name)) is not set|CONFIG_$([regex]::Escape($Name))=.*|CONFIG_$([regex]::Escape($Name))=y)$"
    $found = $false
    $out = foreach ($line in $Lines) {
        if ($line -match $pattern) {
            $found = $true
            $setLine
        } else {
            $line
        }
    }
    if (-not $found) {
        $out += $setLine
    }
    return $out
}

$lines = Get-Content -LiteralPath $Sdkconfig

switch ($Profile) {
    "minimal" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $false
    }
    "camera" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
    }
    "stream" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
    }
    "jpeg-stable" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $true
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "100"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "100"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "6000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "31"
    }
    "jpeg-fast" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $true
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "50"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "50"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "10000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "16"
    }
    "jpeg-voice" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE_VOICE" $true
        $lines = Set-KconfigBool $lines "VOICE_NODE_SPK_ENABLE" $true
        $lines = Set-KconfigBool $lines "VOICE_NODE_SPK_TEST_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VOICE_NODE_SPK_ONLY_TEST" $false
        $lines = Set-KconfigBool $lines "VOICE_NODE_SPK_USE_I2S0" $false
        $lines = Set-KconfigBool $lines "VOICE_NODE_SPK_STEREO_DUPLICATE" $true
        $lines = Set-KconfigValue $lines "VOICE_NODE_SPK_SAMPLE_RATE" "24000"
        $lines = Set-KconfigValue $lines "VOICE_NODE_SPK_QUEUE_BYTES" "32768"
        $lines = Set-KconfigValue $lines "VOICE_NODE_SPK_WRITE_TIMEOUT_MS" "500"
        $lines = Set-KconfigValue $lines "VOICE_NODE_PLAYBACK_START_SUPPRESS_MS" "1200"
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $true
        $lines = Set-KconfigBool $lines "VIDEO_RGB565_BIG_ENDIAN" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_PCLK_INVERT" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "80"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_EVERY_N" "1"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "80"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_JPEG_QUALITY" "16"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_SEND_TIMEOUT_MS" "120"
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QQVGA" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QVGA" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_VGA" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_SVGA" $false
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "10000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "16"
    }
    "jpeg-turbo" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $true
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "33"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "33"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "16000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "8"
    }
    "espdl-fish" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE_VOICE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_HIGH_RES_LLM" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_LOCAL_RULE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "150"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_EVERY_N" "2"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_SEND_TIMEOUT_MS" "200"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "150"
        $lines = Set-KconfigValue $lines "VISION_AI_EVERY_N" "5"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_JPEG_QUALITY" "18"
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QQVGA" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QVGA" $true
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "10000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "16"
    }
    "espdl-fish-safe" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE_VOICE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_HIGH_RES_LLM" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_LOCAL_RULE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $false
        $lines = Set-KconfigBool $lines "VIDEO_RGB565_BIG_ENDIAN" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_PCLK_INVERT" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "200"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_EVERY_N" "3"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_SEND_TIMEOUT_MS" "300"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "200"
        $lines = Set-KconfigValue $lines "VISION_AI_EVERY_N" "5"
        $lines = Set-KconfigValue $lines "VIDEO_JPEG_QUALITY_FAST" "20"
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QQVGA" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QVGA" $false
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "6000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "31"
    }
    "espdl-fish-safe-invert" {
        $lines = Set-KconfigBool $lines "VOICE_NODE_MINIMAL_BOOT_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_ONLY_DIAG" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_START_ON_BOOT" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_ENABLE_VOICE" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_HIGH_RES_LLM" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_MODE_LOCAL_RULE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_ENABLE" $true
        $lines = Set-KconfigBool $lines "VIDEO_STREAM_SENSOR_JPEG" $false
        $lines = Set-KconfigBool $lines "VIDEO_RGB565_BIG_ENDIAN" $false
        $lines = Set-KconfigBool $lines "VISION_NODE_CAMERA_PCLK_INVERT" $true
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_160" $false
        $lines = Set-KconfigBool $lines "ESP_DEFAULT_CPU_FREQ_MHZ_240" $true
        $lines = Set-KconfigValue $lines "ESP_DEFAULT_CPU_FREQ_MHZ" "240"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_PERIOD_MS" "200"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_EVERY_N" "3"
        $lines = Set-KconfigValue $lines "VIDEO_STREAM_SEND_TIMEOUT_MS" "300"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAPTURE_PERIOD_MS" "200"
        $lines = Set-KconfigValue $lines "VISION_AI_EVERY_N" "5"
        $lines = Set-KconfigValue $lines "VIDEO_JPEG_QUALITY_FAST" "20"
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QQVGA" $true
        $lines = Set-KconfigBool $lines "VISION_NODE_FRAME_SIZE_QVGA" $false
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_XCLK_HZ" "6000000"
        $lines = Set-KconfigValue $lines "VISION_NODE_CAMERA_PCLK_DIV" "31"
    }
}

[System.IO.File]::WriteAllLines($Sdkconfig, $lines, [System.Text.UTF8Encoding]::new($false))

Write-Host "Camera profile set to: $Profile"
Write-Host "Next: idf.py build"
