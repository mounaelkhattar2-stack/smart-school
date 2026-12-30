# Build instructions

## Website

From `SMART_SCHOOL_TEST/website`, run `npm run build`. Output is written to `website/dist`; it is a static build only. Do not publish this directory.

## Firmware

Open the separate `.ino` under `firmware/SMART_SCHOOL_TEST_ESP32` in Arduino IDE and compile for the same ESP32 board/core/library versions documented in its README. Or from the repository root run:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --build-path ".\SMART_SCHOOL_TEST\firmware\build" ".\SMART_SCHOOL_TEST\firmware\SMART_SCHOOL_TEST_ESP32"
```

Compile only; this is not authorization to upload or use hardware.
