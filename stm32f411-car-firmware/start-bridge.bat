@echo off
rem ============================================================================
rem  启动小车调试桥接（TCP 8080 + 网页控制台 8000）
rem
rem  用法：双击本文件即可。
rem  想开机自启：Win+R -> shell:startup -> 把本文件的**快捷方式**丢进去。
rem
rem  它做的事：
rem    1. 杀掉可能残留的旧桥接（否则 8080 被占用，新桥接起不来）
rem    2. 起 pc_web.py，日志追加到 tools\web_debug.log
rem
rem  ⚠️ 不要用「以管理员身份运行」—— 桥接不需要管理员权限，
rem     而且以管理员跑会改变 %LOCALAPPDATA% 等环境变量，反而多事。
rem ============================================================================
setlocal
cd /d "%~dp0"

echo [bridge] 正在清理旧的桥接进程...
for /f "tokens=5" %%p in ('netstat -ano ^| findstr ":8080" ^| findstr "LISTENING"') do (
    echo [bridge]   结束占用 8080 的进程 PID=%%p
    taskkill /f /pid %%p >nul 2>&1
)

echo [bridge] 启动 pc_web.py ...
echo [bridge] 网页控制台: http://127.0.0.1:8000
echo [bridge] 小车请连到本机 8080 端口
echo.
python "%~dp0tools\pc_web.py"
if errorlevel 1 (
    echo.
    echo [bridge] ★ 启动失败。检查：python 在不在 PATH 里？
    pause
)
endlocal
