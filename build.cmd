@echo off
if "%PS5_PAYLOAD_SDK%"=="" (
  echo PS5_PAYLOAD_SDK is not set. Example: set PS5_PAYLOAD_SDK=C:\ps5-payload-sdk
  exit /b 1
)
set PATH=%PS5_PAYLOAD_SDK%\bin;%PATH%
make CC=prospero-clang CXX=prospero-clang++ %*
