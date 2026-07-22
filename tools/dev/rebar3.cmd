@echo off
REM Locate rebar3 escript: tools/dev, then %USERPROFILE%\Downloads\rebar3
set "REBAR3_ESCRIPT=%~dp0rebar3"
if not exist "%REBAR3_ESCRIPT%" set "REBAR3_ESCRIPT=%USERPROFILE%\Downloads\rebar3"
if not exist "%REBAR3_ESCRIPT%" (
  echo rebar3 escript not found. Place it next to this script or in %%USERPROFILE%%\Downloads\rebar3
  exit /b 1
)
escript "%REBAR3_ESCRIPT%" %*
