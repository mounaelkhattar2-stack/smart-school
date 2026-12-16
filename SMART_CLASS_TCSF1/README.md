# SMART SCHOOL ESP32 classroom terminal

This is the existing modular ESP32 DevKit V1 firmware. `SMART_CLASS_TCSF1.ino` coordinates the modules in this directory; the archived diagnostic and older sketch folders are separate projects and are not included in this build.

## Current mode and backend boundary

The firmware defaults to `BACKEND_MODE_MOCK=1`. `ENROLL ME` selects the local fixture Mohamed Amine Marzak (display `Marzak`, sensor template ID 1); `ENROLL YASSER` selects Yasser (display `Yasser`, template ID 2). This mapping is firmware mock data only. The sample timetable and RAM-only attendance responses reset at reboot and are not school records. No production backend call is made in mock mode. No attendance, identity, timetable, or absence record is written to NVS or Supabase. Optional Wi-Fi is off without private credential defines; when configured, reconnect attempts are spaced 15 seconds apart after the initial 10-second delay. Wi-Fi state does not change mock responses or imply backend confirmation.

The inspected Supabase project does not provide the required fingerprint-device endpoints or template-to-student mapping. With `BACKEND_MODE_MOCK=0`, the firmware reports the backend unavailable and does not claim an online success. Do not put a privileged Supabase service-role key in the ESP32. The proposed device API contract is documented in `../docs/SMART_SCHOOL_DEVICE_API.md`; production integration remains incomplete and no Supabase production data was changed for this audit.

The current Wi-Fi build reads local credentials from `secrets.h`, which is ignored by Git. Start from `secrets.example.h`; never commit the populated file or print its values. Station MAC, connection IP and RSSI are reported only at runtime when connected. This source change has not yet been verified on the disconnected board. Wi-Fi connection does not enable production backend access; the firmware remains in MOCK mode.

## Fingerprint enrollment and recognition

UART2 uses ESP32 RX GPIO16 and TX GPIO17 at 57600 baud, with a 9600 baud connection fallback. In test mode, send `ENROLL ME` or `ENROLL YASSER`, then press the configured enrollment button. Each person has one template: ID 1 for Marzak and ID 2 for Yasser. Each template requires two successful captures of the same finger. Recognition resolves each ID to its distinct fixture identity.

Enrollment checks both destination slots before writing by reading the AS608 template index table (`ReadIndexTable`, command `0x1F`) and checking the slot bits. The [ZFM-20 series manual](https://sicherheitskritisch.de/files/specifications-2.0-cn.pdf#page=17) documents the 32-byte occupancy map and 256-slot pages. The firmware validates the response type, length, acknowledgment and checksum; any uncertain response stops enrollment. This avoids treating `loadModel()` error codes as a reliable empty-slot test. Each stored model is loaded, the sensor template count must increase by one, and the index bit must become occupied before enrollment can report success. A later failure can leave an already stored template in place; it is reported as failure and never silently erased or treated as a completed registration. Recovery: stop and do not retry against that pair. Keep the pair quarantined, retain the serial output and failed stage, and have an authorized operator establish which slot was newly written before considering the two-step per-slot delete command. If the slot cannot be proven, leave it untouched and reserve the pair. No recovery deletion was run in this audit; existing records were not read, changed, or deleted.

Serial commands include `HELP`, `STATUS`, `ENROLL ME`, `ENROLL YASSER`, `CANCEL`, `SCHEDULE`, `DELETE 1` (slots 1–4) and matching `CONFIRM DELETE 1` within 15 seconds. Deletion is per-slot and requires the two-step confirmation. There is no automatic database erase on startup and no delete-all command. The second button remains reserved and has no reset or deletion action.

Enrollment reports success only after the stored template can be loaded, the total count increases by exactly one, and the slot index bit is occupied. Occupied or uncertain slots fail closed. A failure after storage can leave an unverified template behind; quarantine that ID, retain diagnostics, and do not retry or delete until an authorized operator proves which slot was written. Existing slots were not read or changed during the 2026-12-16 source update.

## Buzzer and other feedback

`BUZZER_DRIVER_INSTALLED=1` is the default. The validated buzzer remains on GPIO27; startup initializes it as an output and drives it LOW. Six distinct elapsed-time patterns are serviced by `Hardware::updateBuzzer()`: registration success, attendance success, duplicate attendance, previous-lesson absence, unknown/unauthorized fingerprint, and hardware/backend error. A previous-absence response is handled only after current attendance is confirmed; the attendance success tone completes before its queued two-tone absence warning, with both success and warning LEDs lit. It does not use the unauthorized-fingerprint pattern. Duplicate attendance also has its own pattern. The main loop services the buzzer alongside buttons, LCD scrolling and Wi-Fi reconnect processing.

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

### Upload instructions (not executed)

Only after the I²C voltage and RTC battery checks are cleared, historical board flash/boot instability is addressed, and the board is authorized for upload, check its current COM port in Device Manager. COM5 was seen during the standalone diagnostic and may have changed. Compile using the command above, then upload the already-built image:

```powershell
& $cli --config-file $cfg upload --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --port COM5 --input-dir ".\build\smart_school_lcd_rtc_verification" ".\SMART_CLASS_TCSF1"
```

Replace COM5 with the current port. This standard upload instruction does not include a full-flash erase option; do not add `--erase-all`/`erase-flash`. No upload was done for this task.

## Audit simulations and physical tests

### Identity and attendance follow-up — 2026-12-16

The mock fingerprint mapping is now template 1 → Mohamed Amine Marzak (`Marzak`) and template 2 → Yasser. The LCD success path displays `Bonjour <name>` / `Entrez` with green LED and the success pattern. If the backend reports a previous-lesson absence after confirming today's attendance, the LCD changes to `Bonjour Yasser` / `ABSENT: VOIR DIR.`, keeps the green LED on alongside the warning LED, and plays the distinct previous-absence pattern. It does not reject today's attendance. Unknown fingerprints and sensor/backend errors retain separate red/error feedback.

This is firmware source and host-simulation behavior only. The active backend is still MOCK; the local SQLite roster, GitHub Pages/Supabase roster, parent links, attendance history and production mappings were not changed. The local previous-session occurrence was not established, and the remote database read failed. The generated Siham/Lina identities and their historical records/parents must be archived or detached safely before record IDs are reused. Correct Massar IDs, parent IDs and the exact lesson occurrence are still needed before the database migration can be written safely.

The initial 2026-12-15 sandbox build attempt used the exact command and paths below but did not reach sketch compilation. A subsequent normal-access retry succeeded, as documented above:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_identity_final_20261216" ".\SMART_CLASS_TCSF1"
```

Arduino CLI reports access denied traversing `%LOCALAPPDATA%\Arduino15\packages` and creating extraction directories under `%LOCALAPPDATA%\Arduino15\tmp`. The current Codex sandbox ACL gives `CodexSandboxUsers` read/execute on Arduino15 and its package directories; Arduino15 `tmp` is also not writable. `%TEMP%` is writable. The package roots inspected are ordinary directories (no reparse-point attributes); Arduino CLI nonetheless reports the `packages` path as a symlink traversal failure. CLI version is 1.5.1 and the ESP32 3.3.11 platform directory exists, but this updated source has no verified compile result. The partial build directory contains only intermediate/core files and a bootloader, no sketch application image. No flash/RAM figures are claimed for this source revision. Do not treat the previous 2026-12-15 build as compiling these edits.

Updated simulations: `python tests/software_simulation.py` — 29 passed, 0 failed. They are Python mock models and source assertions, not ESP32 execution or hardware tests. The local web/API suite passes 23 tests; static page build, browser smoke test, and workflow validation pass. No upload, fingerprint read/write/delete, Supabase write, or physical test was performed.

The local SQLite migration 6 is now applied: existing TCSF1 student record IDs were reused for the two replacement identities, while old Siham/Lina identities, attendance history, and parent links were moved to inactive archive identities in one transaction. Before-migration backup: `../backups/smart-class-before-tcsf1-identity-20261215.sqlite` (local, do not publish). Replacement Massar values are explicit pending-verification placeholders; correct parent associations were not invented. No previous-lesson attendance was written because the exact occurrence was not established. Remote Supabase and Pages data were not updated.

**Build correction:** The initial sandbox attempt was blocked by Arduino15 path permissions, but a normal-access retry compiled this current source successfully. Final result: 943,676/1,310,720 bytes flash (71%) and 48,120/327,680 bytes global RAM (14%). Transcript: `../logs/MASTER_BUILD_ATTEMPT_20261215.log`.

Run host simulations with `python tests/software_simulation.py`. They exercise Python mock models and source-contract assertions for enrollment, template mapping, duplicate attendance, lesson boundaries, buzzer event call sites, French LCD strings and deletion confirmation. They do not execute the embedded C++ runtime or emulate hardware drivers.

Latest host run: **25 passed, 0 failed** (`../logs/SOFTWARE_SIMULATION_LCD_RTC_20261215.log`). Added checks cover blank column 0, 15-column idle formatting and scrolling, December 15, 2026 weekday, explicit time sync without startup adjustment, shared I2C startup, French clock errors, and preserve the previous event/enrollment/network checks. These are Python mocks/source assertions, not ESP32 runtime or physical tests.

Before powering the complete assembly: inspect LCD backpack pull-ups and RTC board/cell; fit the bidirectional LCD I²C level shifter unless measurements prove 3.3 V-safe pull-ups; confirm whether the RTC cell is CR2032 or rechargeable and disconnect any incompatible charging path. Then verify button/LED wiring, LCD display quality, RTC `SETCLOCK` and backup retention, AS608 enrollment/search without deleting records, feedback patterns, and event-loop responsiveness. The workspace also records a separate historical ESP32 flash/boot problem to diagnose before upload. Backend production endpoints and pending offline attendance remain unavailable.
