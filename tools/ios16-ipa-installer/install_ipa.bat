@echo off
chcp 65001 >nul
setlocal enabledelayedexpansion
echo ============================================
echo   Chopin iOS 16 局域网 IPA 一键直装工具
echo ============================================
set "IPA=%~1"
if "%IPA%"=="" (
  set /p "IPA=请把 .ipa 文件拖到此窗口后按回车: "
)
set "IPA=%IPA:"=%"
if not exist "%IPA%" (
  echo 找不到文件: %IPA%
  pause
  exit /b 1
)
set "PHONE_IP=%~2"
if "%PHONE_IP%"=="" (
  if exist "%~dp0store16_stage\ipad\phone_ip.txt" (
    set /p PHONE_IP=<"%~dp0store16_stage\ipad\phone_ip.txt"
  )
)
if "%PHONE_IP%"=="" (
  set /p "PHONE_IP=请输入手机局域网 IP (如 192.168.31.xxx): "
)
echo.
echo 目标手机: http://%PHONE_IP%:18080/install
echo 正在上传并安装: %IPA%
echo (大文件请耐心等待进度条到 100%% 后约 15 秒...)
echo.
curl.exe --progress-bar -X POST --data-binary "@%IPA%" "http://%PHONE_IP%:18080/install"
echo.
echo.
pause
