@echo off
rem Runs the host tests through WSL (needs gcc and make in the default distribution).
rem   run_tests.bat                 unit + golden tests
rem   run_tests.bat sanitize        the same under ASan + UBSan
rem   run_tests.bat diff ORACLE_DIR=/mnt/e/path/to/legacy/sources
pushd "%~dp0"
wsl make %*
popd
