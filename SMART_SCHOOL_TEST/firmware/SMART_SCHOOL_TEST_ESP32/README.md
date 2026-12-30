# SMART SCHOOL TEST ESP32

Separate Arduino sketch for the TEST environment. It uses TEST device/class IDs and server-authoritative slot mappings loaded from the isolated TEST backend. Real local student-to-slot values are not compiled into this source; they are kept in the ignored private mapping manifest and seed the TEST project only.

The public/mock code and `config/fingerprint-mappings.example.json` use fictional placeholder identities and sample slot numbers. They are not assignments for a physical sensor.

Backend configuration is fail-closed by default. Keep Wi-Fi and TEST device credentials in a local ignored `secrets.h` created from `secrets.example.h`. Enrollment remains disabled by default. Do not upload this firmware or enable enrollment for templates already stored on a sensor.

The owner-supplied local map has not been hardware-checked here. No sensor read, erase, enrollment, overwrite or upload occurred.

## Build instructions

From the repository root, Arduino CLI 1.5.1 and the project ESP32 core/libraries are expected:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\SMART_SCHOOL_TEST\firmware\build" ".\SMART_SCHOOL_TEST\firmware\SMART_SCHOOL_TEST_ESP32"
```

This command is documentation only; no build was run during this publication-preparation task.
