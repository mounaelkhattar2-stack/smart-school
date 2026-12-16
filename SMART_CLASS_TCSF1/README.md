# SMART SCHOOL ESP32 classroom terminal

This is the existing modular ESP32 DevKit V1 firmware. `SMART_CLASS_TCSF1.ino` coordinates the modules in this directory; the archived diagnostic and older sketch folders are separate projects and are not included in this build.

## Current mode and backend boundary

The firmware defaults fail-closed with `BACKEND_MODE_MOCK=0` and `SMART_DEVICE_CONFIGURED=0`. `SMART_CLASS_TCSF1/secrets.h` currently contains Wi-Fi settings only; no device Auth identity or production device configuration is provisioned. Project API/database settings exist in ignored `.env`, but their configured project ref currently has no public DNS record and the matching Postgres pooler rejects the tenant. Attendance therefore remains unavailable and is never called confirmed. `BACKEND_MODE_MOCK=1` is an explicit development-only build override: `ENROLL ME` selects Mohamed Amine Marzak (display `Marzak`, sensor template ID 1); `ENROLL YASSER` selects Yasser (display `Yasser`, sensor template ID 2). Mock timetable and RAM-only records are not school data. Wi-Fi reconnect attempts are spaced 15 seconds apart after the initial 10-second delay.

The new authenticated REST RPC `device_submit_fingerprint_attendance` and database migration define the device attendance path. Each terminal uses a dedicated Supabase Auth account with no teacher/admin profile; the RPC runs as SECURITY INVOKER under device-scoped RLS. It resolves template IDs through the scoped mapping, selects the active lesson from the Supabase timetable using Africa/Casablanca server time, writes to the existing attendance table, and returns confirmation only after commit. The existing unique `(occurrence_id, student_id)` key remains the duplicate barrier; device event IDs are idempotent. The function and migration are not deployed; live project access failed because the configured API hostname returned NXDOMAIN and the database pooler returned `tenant/user not found`. No remote student mapping or device Auth identity could be verified. No service-role key is used by firmware or the device attendance RPC. Teacher and parent pages already subscribe to attendance Realtime; Direction now refreshes its dashboard or attendance view on attendance inserts. Live subscription delivery remains unverified.

The firmware reads Wi-Fi and device credentials from ignored local `secrets.h`; start from `secrets.example.h` and never commit the populated file. The station MAC, IP and RSSI are reported after association. This source change is compile/simulation verified only; the ESP32 is disconnected. No Wi-Fi or Supabase runtime connection is claimed. There is no offline attendance queue: when network/backend is unavailable, no acceptance sound plays and attendance is not reported as saved.

## Fingerprint enrollment and recognition

UART2 uses ESP32 RX GPIO16 and TX GPIO17 at 57600 baud, with a 9600 baud connection fallback. In test mode, send `ENROLL ME` or `ENROLL YASSER`, then press the configured enrollment button. Each person has one template: ID 1 for Marzak and ID 2 for Yasser. Each template requires two successful captures of the same finger. Recognition resolves each ID to its distinct fixture identity.

Enrollment checks both destination slots before writing by reading the AS608 template index table (`ReadIndexTable`, command `0x1F`) and checking the slot bits. The [ZFM-20 series manual](https://sicherheitskritisch.de/files/specifications-2.0-cn.pdf#page=17) documents the 32-byte occupancy map and 256-slot pages. The firmware validates the response type, length, acknowledgment and checksum; any uncertain response stops enrollment. This avoids treating `loadModel()` error codes as a reliable empty-slot test. Each stored model is loaded, the sensor template count must increase by one, and the index bit must become occupied before enrollment can report success. A later failure can leave an already stored template in place; it is reported as failure and never silently erased or treated as a completed registration. Recovery: stop and do not retry against that pair. Keep the pair quarantined, retain the serial output and failed stage, and have an authorized operator establish which slot was newly written before considering the two-step per-slot delete command. If the slot cannot be proven, leave it untouched and reserve the pair. No recovery deletion was run in this audit; existing records were not read, changed, or deleted.

Serial commands include `HELP`, `STATUS`, `ENROLL ME`, `ENROLL YASSER`, `CANCEL`, `SCHEDULE`, `DELETE 1` (slots 1–4) and matching `CONFIRM DELETE 1` within 15 seconds. Deletion is per-slot and requires the two-step confirmation. There is no automatic database erase on startup and no delete-all command. The second button remains reserved and has no reset or deletion action.

Enrollment reports success only after the stored template can be loaded, the total count increases by exactly one, and the slot index bit is occupied. Occupied or uncertain slots fail closed. A failure after storage can leave an unverified template behind; quarantine that ID, retain diagnostics, and do not retry or delete until an authorized operator proves which slot was written. Existing slots were not read or changed during the 2026-12-16 source update.

## Buzzer and other feedback

`BUZZER_DRIVER_INSTALLED=1` is the default. The active buzzer remains on GPIO27 through its existing driver. Attendance confirmation uses two 130 ms beeps separated by 240 ms; duplicate is one 130 ms beep; durable-pending (not currently implemented) is three 130 ms beeps separated by 190 ms; unknown fingerprint is one 620 ms beep; backend/sensor error is three 520 ms beeps separated by 250 ms. Previous absence is queued after confirmed acceptance, pauses 500 ms, then plays two 320 ms warning beeps separated by 240 ms. Enrollment success keeps its separate pattern. Patterns are timer-driven by `Hardware::updateBuzzer()`; they do not block the scan loop.

The user reports that the buzzer has been physically tested and works. This audit did not repeat a hardware test. The electrical driver must remain as already wired; do not connect a buzzer directly to an ESP32 GPIO.

## LCD, RTC and schedule

The display is a 16×2 I2C LCD. Column 0 is deliberately written as a blank on both rows as a temporary workaround for the reported clipped first character; idle text starts at column 1 and has 15 visible characters. French accents are transliterated; longer rows scroll at 450 ms intervals. Idle row one displays French weekday, date and RTC time (for example `Mar 15/12 21:31`); row two shows the current/upcoming sample subject and scheduled end time. It no longer replaces the lesson row with the test-mode label. Lesson selection moves to the next lesson at the exact scheduled end. The timetable is still sample/mock data. Attendance is rejected before a lesson starts or when no current lesson exists.

The DS3231 shares SDA GPIO21 and SCL GPIO22. `DisplayManager` initializes `Wire` once on GPIO21/22 before `RtcManager::begin()` uses that bus. Startup checks DS3231 oscillator-stop (`lostPower`) and date validity and never sets the clock automatically. The explicit Serial Monitor command `SETCLOCK` calls the RTC module to set the clock from `__DATE__`/`__TIME__` of that firmware build (the PC's local time when compiled). Compile immediately before synchronizing, with Windows set to `Africa/Casablanca`; enter `SETCLOCK` once after the integrated firmware is running. The DS3231 retains time through normal power cycles only while its backup cell and board are healthy. An absent/invalid clock shows French LCD feedback and blocks attendance. No automatic adjustment occurs on restart.

### Reported standalone tests (2026-12-15)

These are user-reported diagnostic results, not evidence that the integrated application was uploaded or verified on hardware:

- LCD diagnostic sketch compiled; the ESP32 was reported on COM5 at the time. Backpack acknowledged at I²C `0x27`, initialization completed and text writes were accepted. At 3.3 V the backlight was extremely weak; at 5 V it was much brighter. Visible characters were incomplete/partially clipped. LCD panel and backpack pin mapping remain under investigation.
- RTC diagnostic returned registers, advancing seconds and 20.50 °C; temperature changed on touch. It reported `2026-12-13 / Saturday / 23:33:17`, which contains an internal weekday mismatch (December 13, 2026 is Sunday). The calendar/time is therefore invalid and must be corrected explicitly with `SETCLOCK`.
- LCD I²C acknowledgement at 0x27 confirms an address responds, not the PCF8574 chip/pin mapping or safe signal voltage. Cached LiquidCrystal I2C 1.1.2 source uses the common fixed mapping: RS bit 0, R/W bit 1, Enable bit 2, data on bits 4–7, backlight bit 3. The actual board has not been inspected to confirm that layout. Bill Perry's `hd44780_I2Cexp` is justified for a separate diagnostic: it can auto-detect supported backpack mappings and includes `I2CexpDiag` for I²C/LCD memory checks. It is a diagnostic option, not yet substituted into the working module.

## Pin assignments and wiring status

| Actual firmware GPIO | Component assigned in source | Intended map in the task | Previously documented physical connection | Physically verified |
|---:|---|---|---|---|
| 16 | AS608 UART2 RX | AS608 RX | AS608 TX → ESP32 RX GPIO16 (pre-change README; `LCD_REVIEW_REPORT.md`) | No |
| 17 | AS608 UART2 TX | AS608 TX | ESP32 TX GPIO17 → AS608 RX (same records) | No |
| 21 | Shared I2C SDA, low-voltage side | DS3231 SDA; level-shifter LV side | LCD and DS3231 SDA GPIO21 (same records) | No |
| 22 | Shared I2C SCL, low-voltage side | DS3231 SCL; level-shifter LV side | LCD and DS3231 SCL GPIO22 (same records) | No |
| 25 | Success LED | Registration button | LED label GPIO25, 220 Ω resistor; button documented on GPIO32 | No |
| 26 | Warning LED | Reserved button | LED label GPIO26, 220 Ω resistor; reserved button documented on GPIO33 | No |
| 27 | Buzzer | Buzzer | Buzzer signal GPIO27 | User reports tested working; not retested here |
| 32 | Enrollment button | Success LED | Button GPIO32 to GND with internal pull-up | No |
| 33 | Reserved button (no action) | Warning LED | Button GPIO33 to GND with internal pull-up; reserved | No |

The previous records are documentation, not proof of physical connections; they identify GPIO25/26 as LEDs and GPIO32/33 as buttons. All GPIO assignments remain unchanged. GPIO27 remains unchanged. GPIO33 has no reset, attendance-clear, or delete behavior.

**Electrical hold point:** the LCD backpack and RTC board have not been physically inspected or measured. Do not connect/power the complete assembly with LCD I²C lines directly on ESP32 GPIOs. A 5 V LCD supply does not make its SDA/SCL safe: backpack pull-ups may rise to its VCC. Use a bidirectional 3.3 V↔5 V I²C level shifter for the LCD branch unless inspection proves its pull-ups are removed/limited to 3.3 V. Keep ESP32 and DS3231 on a 3.3 V-pulled low side; connect the 5 V LCD backpack only on the shifter high side. Share ground. Inspect the RTC board and identify its coin cell before leaving it powered: ZS-042-like boards may have a simple diode/resistor charge path intended for a rechargeable LIR2032. If the cell is a non-rechargeable CR2032, verify that charging path is disconnected before any permanent arrangement. Board resemblance alone cannot establish its exact circuit or battery.

```text
ESP32 GPIO21 SDA ──┬── DS3231 SDA (low bus, 3.3 V pull-ups)
                   └── shifter LV1 ── shifter HV1 ── LCD backpack SDA
ESP32 GPIO22 SCL ──┬── DS3231 SCL (low bus, 3.3 V pull-ups)
                   └── shifter LV2 ── shifter HV2 ── LCD backpack SCL
ESP32 3V3 ───────────── DS3231 VCC; shifter LV reference
ESP32 5V/VIN ────────── LCD VCC (5 V); shifter HV reference
GND ─────────────────── common to every module and shifter

AS608: 5V/VIN, GND; sensor TX → ESP32 GPIO16 (RX), sensor RX ← GPIO17 (TX), 57600 baud
Registration button: GPIO32 ↔ button ↔ GND   |   Reserved button: GPIO33 ↔ button ↔ GND
Success LED: GPIO25 → its own series resistor → LED → GND
Warning LED: GPIO26 → its own series resistor → LED → GND
Buzzer signal: GPIO27 (existing validated driver); buzzer enabled by default
```

| Module | Power and exact signals | Verification status |
|---|---|---|
| ESP32 DevKit V1 | GPIO21 SDA/GPIO22 SCL low bus; GPIO16 RX2/GPIO17 TX2 to AS608; GPIO25 success LED; GPIO26 warning LED; GPIO27 buzzer; GPIO32 enrollment button; GPIO33 reserved button | Pin configuration is source-verified; physical wiring is not verified except user-reported GPIO27 buzzer test |
| AS608 | VCC 5V/VIN; GND; sensor TX → GPIO16; sensor RX ← GPIO17; 57600 baud | Prior pin documentation only; physical signals unverified |
| 16×2 LCD backpack | VCC 5V; GND; SDA/SCL only on level-shifter HV side; address observed as 0x27 | Standalone diagnostic response reported; integrated display and safe bus voltage not verified |
| DS3231 | VCC 3.3V; GND; SDA/SCL on ESP32 low bus; backup-cell arrangement pending cell/board inspection | Standalone I²C/time-register response reported; correct time/retention not verified |
| Buttons | GPIO32 enrollment to GND; GPIO33 reserved to GND | Firmware behavior reviewed; physical connections not verified |
| LEDs | GPIO25 success and GPIO26 warning; each LED has its own series resistor and GND return | Source pins reviewed; physical connections not verified |
| Buzzer | GPIO27 through the existing validated driver; common GND | User reports physically tested; not retested here |

All grounds are common. `VCC=5 V` on the LCD must not be taken as evidence that its I²C pull-ups are safe for ESP32 pins.

The level shifter arrangement above is the safe wiring recommendation until actual board pull-ups are proven safe. No complete-system power-on is advised while this hold point or the RTC battery/charge-path check is unresolved.

## Module structure

- `SMART_CLASS_TCSF1.ino`: setup, event routing, attendance policy and UI orchestration.
- `config.h`: compile-time pins, baud rates and test-mode defaults.
- `hardware.*`: LEDs, debounced buttons, and nonblocking buzzer patterns.
- `fingerprint_manager.*`: AS608 protocol, recognition, two-template enrollment and slot operations.
- `display_manager.*`: LCD initialization, French text conversion, screen ownership and scrolling.
- `rtc_manager.*`: DS3231 validity, formatting, authenticated synchronization and explicit `SETCLOCK` build-time sync.
- `schedule_manager.*`: current/next sample lesson selection and occurrence keys.
- `attendance_manager.*`: attendance delegation to the selected backend.
- `backend_manager.*`: mock enrollment/identity fixtures, duplicate simulation and backend selection.
- `network_manager.*`: optional station connection and timed reconnect; private build defines supply Wi-Fi credentials.
- `diagnostics.*`: serial command parsing and status output.

The modules are not circularly dependent. The active tree does not store attendance in NVS. Hardcoded student labels and schedule values are confined to mock mode. Network availability does not cause mock events to be sent to production.

## Libraries and compile

The documented toolchain is Arduino CLI 1.5.1, ESP32 Arduino core 3.3.11, Adafruit Fingerprint Sensor Library 2.1.4, RTClib 2.1.4, Adafruit BusIO 1.17.4, and LiquidCrystal I2C 1.1.2 (Frank de Brabander). `Preferences` is not used by this active firmware.

Compile only (no upload):

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_lcd_rtc_verification" ".\SMART_CLASS_TCSF1"
```

The current Wi-Fi/identity revision compiled successfully with the default buzzer setting. Arduino CLI 1.5.1, ESP32 core 3.3.11; flash 943,676/1,310,720 bytes (71%); global RAM 48,120/327,680 bytes (14%), 279,560 bytes remaining. The sole warning is LiquidCrystal I2C's AVR architecture metadata on ESP32. The exact command and output are in `../logs/MASTER_BUILD_ATTEMPT_20261215.log`. The initial sandbox run failed on Arduino15 ACL access; the successful retry used normal Windows toolchain access. Compile does not prove hardware operation or electrical safety.

Final buzzer and Supabase integration source compiled on 2026-12-16 with the default buzzer enabled. Exact normal build command:

```powershell
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_attendance_final_default_20261216" ".\SMART_CLASS_TCSF1"
```

Exit 0; flash 943,260/1,310,720 bytes (71%); global RAM 50,168/327,680 bytes (15%), 277,512 free. A second build with `--build-property 'compiler.cpp.extra_flags=-DSMART_DEVICE_CONFIGURED=1'` also exited 0; flash 1,082,996 bytes (82%), globals 53,280 bytes (16%), 274,400 free. Transcripts: `../logs/ATTENDANCE_BUILD_FINAL_DEFAULT_20261216.log` and `../logs/ATTENDANCE_BUILD_FINAL_CONFIGURED_20261216.log`. Both report only the LiquidCrystal I2C AVR architecture metadata warning. The configured build compiles the Supabase branch; it does not authenticate or write to a live project.

### Upload instructions (not executed)

Only after the I²C voltage and RTC battery checks are cleared, historical board flash/boot instability is addressed, and the board is authorized for upload, check its current COM port in Device Manager. COM5 was seen during the standalone diagnostic and may have changed. Compile using the command above, then upload the already-built image:

```powershell
& $cli --config-file $cfg upload --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --port COM5 --input-dir ".\build\smart_school_lcd_rtc_verification" ".\SMART_CLASS_TCSF1"
```

Replace COM5 with the current port. This standard upload instruction does not include a full-flash erase option; do not add `--erase-all`/`erase-flash`. No upload was done for this task.

## Audit simulations and physical tests

### Identity and attendance follow-up — 2026-12-16

The mock fingerprint mapping is now template 1 → Mohamed Amine Marzak (`Marzak`) and template 2 → Yasser. The LCD success path displays `Bonjour <name>` / `Entrez` with green LED and the success pattern. If the backend reports a previous-lesson absence after confirming today's attendance, the LCD changes to `Bonjour Yasser` / `ABSENT: VOIR DIR.`, keeps the green LED on alongside the warning LED, and plays the distinct previous-absence pattern. It does not reject today's attendance. Unknown fingerprints and sensor/backend errors retain separate red/error feedback.

This is firmware source and host-simulation behavior only. The normal device build now fails closed with backend unavailable; mock mode requires an explicit development override. The authenticated Supabase RPC path is implemented in source and a local migration, but not deployed. Local SQLite migration 6 reuses the two authorized student IDs, archives Siham/Lina as inactive identities, and preserves their attendance and parent links on those archive records. It does not update the GitHub Pages/Supabase roster or production mappings. The active Marzak/Yasser rows currently have no parent records; the archived parent accounts remain on the archived students and were not transferred. Replacement Massar IDs and correct parent links remain pending verification. The exact previous-session occurrence is not established, so no attendance status was written.

The initial 2026-12-15 sandbox build attempt used the exact command and paths below but did not reach sketch compilation. A subsequent normal-access retry succeeded, as documented above:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_identity_final_20261216" ".\SMART_CLASS_TCSF1"
```

The restricted sandbox initially could not write under `%LOCALAPPDATA%\Arduino15\tmp`; those paths are ordinary directories, not reparse points. The exact final source was then compiled successfully with normal Windows access using Arduino CLI 1.5.1 and ESP32 core 3.3.11, in both the default fail-closed configuration and the configured Supabase code path. Final flash/RAM metrics and exact commands are recorded above; no libraries were reinstalled or upgraded. Compile does not establish backend or hardware operation.

Updated simulations: `python tests/software_simulation.py` — 32 passed, 0 failed. They are Python mock models and source assertions, not ESP32 execution or hardware tests. The local web/API suite passes 23 tests; static page build, browser smoke test, and workflow validation pass. No upload, fingerprint read/write/delete, Supabase write, or physical test was performed.

The local SQLite migration 6 is now applied: existing TCSF1 student record IDs were reused for the two replacement identities, while old Siham/Lina identities, attendance history, and parent links were moved to inactive archive identities in one transaction. Before-migration backup: `../backups/smart-class-before-tcsf1-identity-20261215.sqlite` (local, do not publish). Replacement Massar values are explicit pending-verification placeholders; correct parent associations were not invented. No previous-lesson attendance was written because the exact occurrence was not established. Remote Supabase and Pages data were not updated.

**Build correction:** The Arduino15 package cache is installed and usable, but a restricted sandbox invocation cannot write `Arduino15\tmp`; its `packages` and `tmp` folders are not reparse points. A normal Windows access build succeeded for this source (exact final run below). No library was reinstalled or upgraded. This does not establish runtime behavior.

Run host simulations with `python tests/software_simulation.py`. They exercise Python mock models and source-contract assertions for enrollment, template mapping, duplicate attendance, lesson boundaries, buzzer event call sites, French LCD strings and deletion confirmation. They do not execute the embedded C++ runtime or emulate hardware drivers.

Latest host run for this task: **32 passed, 0 failed** (`../logs/SOFTWARE_SIMULATION_20261216.log`). It covers all six buzzer event classes and pulse timings, previous-absence acceptance, duplicate/idempotency rules, Direction Realtime refresh wiring, enrollment source contracts, and existing LCD/RTC/network invariants. These are Python mocks/source assertions, not ESP32 runtime or physical tests.

Before powering the complete assembly: inspect LCD backpack pull-ups and RTC board/cell; fit the bidirectional LCD I²C level shifter unless measurements prove 3.3 V-safe pull-ups; confirm whether the RTC cell is CR2032 or rechargeable and disconnect any incompatible charging path. Then verify button/LED wiring, LCD display quality, RTC `SETCLOCK` and backup retention, AS608 enrollment/search without deleting records, feedback patterns, and event-loop responsiveness. The workspace also records a separate historical ESP32 flash/boot problem to diagnose before upload. Production backend provisioning/deployment is pending, and there is no durable offline attendance queue.
