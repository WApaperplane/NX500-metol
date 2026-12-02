@echo off
setlocal
set "nxpython=%LocalAppData%\Programs\Python\Python310\python.exe"
if exist "%nxpython%" (
  "%nxpython%" -B -X utf8 "%~dp0native_peer.py" %*
) else (
  py -3 -B -X utf8 "%~dp0native_peer.py" %*
)
set "nxresult=%errorlevel%"
pause
exit /b %nxresult%
