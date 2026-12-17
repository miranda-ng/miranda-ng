@echo off
rem AI-assisted (Claude, Anthropic).
rem
rem Fetches libthreema (AGPL-3.0-only) from the Threema Desktop repository in a fixed,
rem tested version into protocols\Threema\libthreema.

setlocal
set THREEMA_DESKTOP_COMMIT=95fa117c93bf56a0517bccdf74340d4129a5c05a
set DEST=%~dp0libthreema
set TMPDIR=%~dp0.threema-desktop

if exist "%DEST%\lib\Cargo.toml" (
	echo libthreema is already present: %DEST%
	exit /b 0
)

git clone --filter=blob:none --no-checkout https://github.com/threema-ch/threema-desktop.git "%TMPDIR%" || exit /b 1
pushd "%TMPDIR%"
git sparse-checkout set packages/libthreema-wasm/libs/libthreema || exit /b 1
git checkout %THREEMA_DESKTOP_COMMIT% || exit /b 1
popd

move "%TMPDIR%\packages\libthreema-wasm\libs\libthreema" "%DEST%" || exit /b 1
rmdir /s /q "%TMPDIR%"
echo libthreema copied to %DEST%.
