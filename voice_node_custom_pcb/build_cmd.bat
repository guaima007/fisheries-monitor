@echo off
chcp 65001 >nul
cd /d E:\software_prj\esp_prj\voice_node_custom_pcb

echo ============================================
echo  Cleaning old build...
echo ============================================
rmdir /s /q build 2>nul 2>&1
if exist build (
    echo Build directory locked, trying to continue anyway...
)

echo.
echo ============================================
echo  Activating ESP-IDF v6.0.1...
echo ============================================
call E:\esp\v6.0.1\esp-idf\export.bat
if %ERRORLEVEL% neq 0 (
    echo ERROR: ESP-IDF activation failed
    pause
    exit /b 1
)

echo.
echo ============================================
echo  Building voice_node_custom_pcb...
echo ============================================
idf.py build
if %ERRORLEVEL% equ 0 (
    echo.
    echo ============================================
    echo  BUILD SUCCESS!
    echo ============================================
) else (
    echo.
    echo ============================================
    echo  BUILD FAILED - check errors above
    echo ============================================
)
pause
