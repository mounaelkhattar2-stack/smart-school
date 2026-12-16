# SMART SCHOOL TCSF1 — Engineering audit report

**Date:** 2026-12-15
**Scope:** Active modular firmware in `SMART_CLASS_TCSF1/`, its host simulation, and its build attempt. No upload, flash erase, LittleFS operation, NVS mutation, fingerprint deletion, or Supabase production operation was performed. The user reports the GPIO27 buzzer works physically; this audit did not repeat that test.

## Offline master-task verification — 2026-12-15

**Final compilation correction:** the initial sandbox build failed on Arduino15 permissions, but the normal-access retry succeeded. Current source, default buzzer enabled: **PASS**, Arduino CLI 1.5.1 / ESP32 core 3.3.11, exit code 0. Flash 943,676/1,310,720 bytes (71%); global RAM 48,120/327,680 bytes (14%), 279,560 bytes remaining. The only warning is LiquidCrystal I2C AVR architecture metadata on ESP32. Full transcript: `logs/MASTER_BUILD_ATTEMPT_20261215.log`. This supersedes the “not compiled” wording later in this audit section. No hardware behavior is implied.

### Verified local data changes

The explicit authorization to replace the two existing TCSF1 students was applied to the local SQLite database through schema migration 6. Existing IDs are reused: `ELV-TCSF1-01` is now active Mohamed Amine Marzak (position 1) and `ELV-TCSF1-02` is now active Yasser (position 2). The old Siham and Lina identities are inactive archive records. Their existing attendance (24 records each), parent records, and parent accounts remain associated with the archived identities, while attendance snapshots retain their original names. Active TCSF1 roster queries exclude the archived identities. Database foreign-key and integrity checks passed. A consistent pre-migration backup is stored locally at `backups/smart-class-before-tcsf1-identity-20261215.sqlite` and must not be committed or published.

Verified Massar IDs and correct parent-to-replacement relationships were not available. The two new active rows therefore have explicit pending-verification Massar placeholders and no parent association; no old parent name or contact was copied. The replacement must not be considered production-verified until these missing values are supplied and checked. The requested PRESENT/ABSENT statuses were not written: the exact previous lesson occurrence was not identified. The mock scenario tests inject Marzak PRESENT and Yasser ABSENT as separate prior-session states, record current attendance for both, and then produce the separate Yasser absence warning.

No remote Supabase or Pages database was read/written successfully. No live change is claimed.

### Firmware configuration and build status

Wi-Fi configuration now reads the local ignored `SMART_CLASS_TCSF1/secrets.h`; the tracked `secrets.example.h` contains placeholders only. The supplied credential remains untracked and was not included in this report or source history. Station MAC/IP/RSSI logging is source-reviewed only. The ESP32 is disconnected, so no Wi-Fi association or runtime network value has been verified. Backend mode remains MOCK, and the device has no production-authenticated attendance endpoint.

The requested default compile was attempted with buzzer enabled:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
& $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_master_20261215" ".\SMART_CLASS_TCSF1"
```

Arduino CLI 1.5.1 failed before compiling sketch sources. It reported access denied traversing `%LOCALAPPDATA%\Arduino15\packages` and creating temporary package directories under `%LOCALAPPDATA%\Arduino15\tmp`. ESP32 core 3.3.11 and its installed toolchain exist. ACL inspection found the sandbox has read/execute but not write access on Arduino15 paths; `%TEMP%` is writable. The inspected `packages` and `tmp` paths are plain directories, not reparse points, despite Arduino CLI's symlink wording. The build folder has only intermediate/core files and a bootloader image, not `SMART_CLASS_TCSF1.ino.bin`. An elevated retry did not yield a verifiable successful transcript. **This source revision is not compiled; no flash or RAM usage is available.**

### Checks run

- `python tests/software_simulation.py`: **29 passed**. Covers the six distinct buzzer event types, current attendance despite a separate prior-absence warning, duplicate prevention, mapping, enrollment verification and occupied-slot protection, and Wi-Fi/mock boundaries. These are host simulations/source assertions, not embedded firmware execution.
- `npm run check`: **23 passed, 0 failed**, including the SQLite archive migration, API active-roster behavior, and parent/history preservation.
- `npm run build:pages`: **passed**.
- `npm run test:pages:static`: **passed** (static/browser rendering and access-boundary smoke checks; authenticated role workflows are outside this smoke test).
- `npm run validate:workflows`: **passed**.

No upload, physical test, fingerprint read/write/delete, Supabase write, LittleFS operation, or separate full-flash diagnostic change occurred. LCD/RTC, AS608 recognition/enrollment, GPIO signals, LED/buzzer patterns, station reconnection, and power/electrical safety remain unverified on hardware. NTP-based RTC synchronization and production backend integration are not implemented. The next software step is restore Arduino15 access and compile this exact revision. The next data step is verify real Massar/parent mappings and the exact lesson occurrence; only then replace placeholders or write lesson attendance. Physical validation follows when the board is connected.

## Summary

The buzzer is enabled by default (`BUZZER_DRIVER_INSTALLED=1`) at the existing GPIO27, initializes LOW as an output, and uses elapsed-time pattern servicing without `delay()` inside the pattern implementation. Six distinct event paths now have different patterns: enrollment success, attendance success, duplicate attendance, previous-lesson absence, unknown fingerprint, and hardware/backend error. Prior-lesson absence is warned only after current attendance is confirmed and uses its own pattern, not the unauthorized pattern. Enrollment requires both models to load and the sensor template count to rise after each save.

The requested full audit and documentation are complete as a source review, with limits called out below. One important hardware mismatch remains: the active pin map assigns LEDs to GPIO25/26 and buttons to GPIO32/33, while the requested map assigns buttons to GPIO25/26 and LEDs to GPIO32/33. Available workspace records do not verify the physical wiring. The map was left unchanged to avoid moving working connections without physical confirmation. The second button has no action.

The clean default compile **passed** after running Arduino CLI with reviewed access to its existing toolchain. CLI is 1.5.1, core is ESP32 3.3.11, the buzzer default is enabled, and the latest LCD/RTC source builds to 941,588 bytes flash and 48,112 bytes global RAM. The only warning is the LCD library's AVR architecture metadata warning. The sandbox cause was confirmed: `Arduino15`, `packages`, and `tmp` have read/execute but no write permission for the Codex sandbox account; `Arduino15\tmp` rejects file creation, while `%TEMP%` permits it. PowerShell and `fsutil` show `packages` and `tmp` are normal directories, not reparse points. The installed CLI and ESP32 platform are present. See `SMART_SCHOOL_LCD_RTC_BUILD_20261215.log` and the earlier environment details in `SMART_SCHOOL_BUILD_VERIFY_20261214.log`.

## Findings and corrections

1. **Buzzer default and event wiring:** default `BUZZER_DRIVER_INSTALLED=1` and GPIO27/electrical implementation are preserved. Startup selects OUTPUT and LOW. Six patterns distinguish registration success, attendance success, duplicate, previous absence, unknown/unauthorized, and errors. Absence and duplicate were previously routed through success/unauthorized patterns; those confusing overlaps were fixed. `updateBuzzer()` runs from the main loop and pattern updates themselves do not block. Other controller paths still contain short delays, and enrollment capture loops may wait up to 30 seconds per impression and 15 seconds for removal; these pause Wi-Fi/button/UI servicing during enrollment. The existing workflow was kept; this limit is documented rather than redesigned.
2. **Enrollment:** test slots are ME 1–2 and brother 3–4; recognition maps each pair to one test identity. Enrollment takes four images and refuses invalid first IDs. The earlier occupancy check used `loadModel()` error codes to infer an empty slot; that is not a reliable occupancy bitmap and could reject valid empty IDs or treat protocol errors ambiguously. It now reads AS608 `ReadIndexTable` command `0x1F`, validates ACK/type/length/checksum, and checks both target bits before any capture. The [ZFM-20 series manual](https://sicherheitskritisch.de/files/specifications-2.0-cn.pdf#page=17) specifies the index table's 32-byte bitmap and page layout. Any read uncertainty fails closed. After each store, the firmware loads the model, checks that count increased by one, and confirms the index bit is occupied before registration success. A partial save can remain if a later step fails; there is no automatic deletion. Recovery is to stop and quarantine that assigned pair; do not retry or delete until an authorized operator can prove the newly written slot. If it cannot be proved, leave it untouched. Startup only reads template count; there is no automatic database erase. There is no delete-all command; individual deletion requires exact two-step confirmation. No live sensor records were inspected or changed.
3. **LCD/RTC/schedule:** latest follow-up reserves LCD column 0 as blank, displays weekday/date/current RTC time on row 1 and current/upcoming mock subject/end time on row 2, with scrolling after the leading blank. The mode label no longer replaces the lesson. `SETCLOCK` explicitly sets from the PC-local compile timestamp; startup never adjusts the clock. Validity/lost-power checks and French errors remain. Limitation: the schedule is test data; reported standalone LCD/RTC diagnostics do not prove integrated operation.
4. **Attendance:** known mock template IDs resolve to their matching fixtures; unknown IDs are refused. Current/next lesson is computed from the RTC date/time; attendance before lesson start or outside lessons is rejected. Duplicate checks cover student plus occurrence and event ID in a bounded eight-entry mock RAM cache. A previous-lesson absence warning happens only after current attendance returns confirmed, so it cannot suppress that write. The active mock backend currently returns UNKNOWN for previous-lesson status and never fabricates an absence. Mock records are RAM-only and visibly labeled test data. Production backend mode is unavailable; no online confirmation is claimed without a backend reply.
5. **Pins/electrical:** I2C 21/22, AS608 UART2 RX/TX 16/17 at 57600 primary, and buzzer GPIO27 match the request. The previous hardware records (preserved pre-change README and `LCD_REVIEW_REPORT.md`) document LEDs on GPIO25/26 and buttons on GPIO32/33; this matches current source but differs from the newly intended map. Physical connections are unverified except the user-reported GPIO27 buzzer test. All current assignments remain unchanged. The reserved GPIO33 button is inert.
6. **Architecture/security:** active modules have clear ownership and no circular includes found. Mock identities/schedule are confined to mock code. Firmware has no privileged Supabase key; Wi-Fi credentials are accepted only through private build defines. Mock mode does not call production. Device fingerprint endpoints are still missing; production integration is not complete. Attendance uses no NVS persistence. The backend's network-available argument is currently informational/unused. No unsafe full-database delete or startup erase was found.

## GPIO documentation comparison

| Firmware GPIO | Current component | Intended component | Previously documented physical connection | Physical verification |
|---:|---|---|---|---|
| 16 | AS608 UART2 RX | AS608 RX | AS608 TX → ESP32 RX GPIO16 | No |
| 17 | AS608 UART2 TX | AS608 TX | ESP32 TX GPIO17 → AS608 RX | No |
| 21 | Shared I2C SDA, low side | ESP32 + DS3231 + shifter LV1 | Both SDA lines GPIO21; actual voltage unverified | No |
| 22 | Shared I2C SCL, low side | ESP32 + DS3231 + shifter LV2 | Both SCL lines GPIO22; actual voltage unverified | No |
| 25 | Success LED | Registration button | LED label GPIO25 with 220 Ω resistor; button listed on GPIO32 | No |
| 26 | Warning LED | Reserved button | LED label GPIO26 with 220 Ω resistor; reserved button listed on GPIO33 | No |
| 27 | Buzzer | Buzzer | Signal GPIO27 | User reports tested working; not retested |
| 32 | Enrollment button | Success LED | Button to GND, internal pull-up | No |
| 33 | Reserved button, inert | Warning LED | Button to GND, internal pull-up; reserved | No |

The previous records are the pre-change firmware README and `LCD_REVIEW_REPORT.md`. No pin was moved because these records conflict with the intended map and do not prove the board's actual wiring.

## LCD/RTC update, build and electrical hold point — 2026-12-15

- LCD writes a blank to column 0 on both lines; text and scrolling use columns 1–15. Idle row 1 displays weekday/date/current RTC time and row 2 keeps the current/upcoming sample subject with scheduled end time. `DisplayManager` remains independent from attendance/fingerprint logic.
- `SETCLOCK` explicitly calls `RtcManager::synchronizeFromBuildTime()`, using the PC-local `__DATE__`/`__TIME__` timestamp. The host was `Africa/Casablanca` UTC+01:00 during this task. Startup only checks `rtc.lostPower()`/validity. No RTC adjustment or firmware upload was performed. RTClib `adjust()` clears the DS3231 OSF.
- User-reported standalone LCD test: sketch compiled, ESP32 appeared on COM5 at test time, backpack ACK at 0x27, init and text writes completed; backlight was extremely weak at 3.3 V and brighter at 5 V; characters remained incomplete/clipped. The RTC standalone test returned advancing seconds, 20.50 °C changing with touch, and date/time registers `2026-12-13 / Saturday / 23:33:17`. Note the observed weekday conflicts with that date: Dec 13, 2026 is Sunday. These diagnostics do not prove integrated firmware operation.
- Inspected cached LiquidCrystal I2C 1.1.2 source: fixed mapping RS=bit0, RW=bit1, Enable=bit2, data=bits4–7, backlight=bit3. The configured library source folder was absent; the exact cached archive was extracted under the build verification library directory (no upgrade). The actual backpack mapping remains unknown. Bill Perry's [`hd44780_I2Cexp`](https://github.com/duinoWitchery/hd44780/blob/master/hd44780ioClass/hd44780_I2Cexp.h) and [`I2CexpDiag`](https://github.com/duinoWitchery/hd44780/blob/master/examples/ioClass/hd44780_I2Cexp/I2CexpDiag/I2CexpDiag.ino) are justified as isolated diagnostic tools because the library supports backpack mapping detection and LCD/I²C diagnostics; the active driver has not been replaced.
- **Electrical hold:** no actual backpack/RTC board inspection or SDA/SCL voltage measurement is available. ESP32 GPIOs are not 5 V tolerant ([Espressif datasheet](https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf)). Use a bidirectional level shifter on the LCD branch: ESP32 GPIO21/22 and DS3231 SDA/SCL at the 3.3 V side; LCD backpack SDA/SCL at the shifter's 5 V side. Common ground; LCD VCC 5 V, DS3231 VCC 3.3 V. Do not connect/power the assembled I²C bus directly until its pull-ups are proven safe. Identify the RTC cell and charging components before permanent powered operation: ZS-042-style boards may charge a cell through a resistor/diode ([example board schematic](https://dctrl.fi-b.unam.mx/~salva/Curso_AIDA_TIVA%20enero%202022/Docs_CIBM_SEIC/Info_RTR_DS3231/Diagrama%20y%20foto%20de%20%20Modulo%20ZS-042.pdf)); CR2032 is non-rechargeable. This actual board's battery/circuit are unknown.
- Latest clean compile passed: 941,588/1,310,720 flash (71%), 48,112/327,680 RAM (14%), buzzer default enabled; one AVR metadata warning. Transcript: `SMART_SCHOOL_LCD_RTC_BUILD_20261215.log`. Simulations: 25 passed, 0 failed, source contracts/Python models only (`SOFTWARE_SIMULATION_LCD_RTC_20261215.log`).
- Exact wiring assignments remain unchanged: AS608 VCC 5V/VIN, GND, sensor TX→ESP GPIO16 RX and RX←GPIO17 TX at 57600; LCD 5V/GND through safe translated SDA/SCL; DS3231 3.3V/GND and low-side SDA/SCL; enrollment button GPIO32 to GND; reserved GPIO33 to GND inert; success LED GPIO25 and warning LED GPIO26 each with own resistor; buzzer GPIO27, enabled; all GND common. No whole-assembly power-on advised pending the electrical hold checks.
- Normal upload command is documented in the README. COM5 is historical test evidence, not confirmed current. No upload, full-flash erase, fingerprint deletion, NVS/LittleFS change, Supabase change, or physical wiring modification was performed.

## Changed files

- `SMART_CLASS_TCSF1/fingerprint_manager.cpp`: verify template count after each stored model.
- `SMART_CLASS_TCSF1/fingerprint_manager.h/.cpp`: read-only index bitmap occupancy check with response checksum validation.
- `SMART_CLASS_TCSF1/hardware.h/.cpp`: add distinct nonblocking patterns for duplicate and prior-absence events.
- `SMART_CLASS_TCSF1/SMART_CLASS_TCSF1.ino`: route duplicate/absence outcomes to their own patterns; retain current attendance confirmation before the prior-absence alert.
- `SMART_CLASS_TCSF1/README.md`: complete operating, wiring, backend, test, and limitation documentation.
- `tests/software_simulation.py`: simulate six separate event patterns, current-attendance success with previous absence, enrollment count verification, mapping, boundaries and LCD contracts.
- `SMART_CLASS_TCSF1/display_manager.cpp`: reserve first LCD column and scroll within remaining 15 columns.
- `SMART_CLASS_TCSF1/rtc_manager.h/.cpp`: explicit PC build-time `SETCLOCK` sync inside RTC module.
- `SMART_CLASS_TCSF1/SMART_CLASS_TCSF1.ino`: keep lesson row on subject/end time and route explicit clock sync.
- `logs/CODE_AUDIT_REPORT.md`: this report.
- `logs/ENGINEERING_JOURNAL.md`: audit continuation entry.
- LCD/RTC follow-up logs and exact cached LCD library staging under `build/`.
- Compile and simulation output logs in `logs/`.

Pre-verification firmware/docs/test/report snapshot: `backups/SMART_CLASS_TCSF1_pre_functional_verification_20261214_234503/`. Earlier audit snapshots remain in `backups/`.

## Verification

- Host simulation command: `python tests/software_simulation.py`.
- Latest result: 25 passed, 0 failed; see `SOFTWARE_SIMULATION_LCD_RTC_20261215.log`. These are Python mocks/source assertions, not execution of embedded C++.
- Exact PowerShell compile command and output are recorded in `SMART_SCHOOL_BUILD_FINAL_20261215.log`; it used the installed Arduino CLI 1.5.1, ESP32 core 3.3.11 and FQBN `esp32:esp32:esp32:UploadSpeed=115200`, default buzzer enabled. Clean build path: `build/smart_school_final_verification`; final incremental recompile after packet-validation edits exited 0. Flash 940,392/1,310,720 bytes (71%); global RAM 48,112/327,680 bytes (14%), 279,568 remaining.
- Latest clean build: `build/smart_school_lcd_rtc_verification`; 941,588 bytes flash (71%), 48,112 bytes RAM (14%). Exact command and output are in `SMART_SCHOOL_LCD_RTC_BUILD_20261215.log`. One warning: LiquidCrystal I2C 1.1.2 declares AVR architecture metadata while compiling for ESP32. It compiled and linked; this says nothing about safe I²C voltage.

## Remaining work and limits

- Resolve GPIO25/26 versus GPIO32/33 from actual wiring documentation or safe board inspection before changing assignments.
- Apply the documented partial-enrollment recovery only after proving the exact newly written template slot and getting operator authorization; no deletion was made here.
- Hardware test LCD and DS3231 detection, safe I2C levels, AS608 enrollment/search, protected slot refusal and count verification, feedback patterns, and button function. Do not erase existing templates.
- Enrollment waits are blocking for up to 30 seconds per image and 15 seconds per finger removal (up to about 165 seconds for the full four-capture path). This is acceptable for the current supervised prototype but pauses button, LCD, serial-command and Wi-Fi work while enrollment is active. A cooperative enrollment state machine is only needed if those services must remain live during capture.
- Implement and authenticate the device API before production; test confirmed, rejected, duplicate, unavailable and offline-pending semantics against a disposable backend. The current firmware has no production pending-event queue.
- Resolve the separate historical board flash/boot instability before any upload. No physical test or upload is claimed here.

## Identity and attendance follow-up — 2026-12-16

### Source changes

- The active firmware MOCK fixtures now map template 1 to Mohamed Amine Marzak (`Marzak`) and template 2 to Yasser. `ENROLL ME` and `ENROLL YASSER` each target only their assigned slot. Each enrollment takes two captures for one template. Recognition resolves each ID to the matching identity.
- The success screen is `Bonjour <display name>` / `Entrez`, with green LED and success buzzer. When a backend response says the student was absent in the previous lesson, that branch runs only after `AttendanceResult::CONFIRMED`: it shows `Bonjour <name>` / `ABSENT: VOIR DIR.`, keeps success and warning LEDs lit, and plays the distinct previous-absence warning. It does not reject or undo current attendance. Duplicate, unknown fingerprint, and sensor/backend errors retain separate feedback.
- The prior-absence tone is queued behind the active success tone; the warning no longer cancels the success feedback. The queue remains timer-driven and nonblocking.
- Sensor response code 9 is identified as `NO_MATCH`; code 23 is not assigned a vendor-specific meaning and now logs as `UNRECOGNIZED_MODULE_STATUS` with decimal/hex status. Unknown fingerprint remains an unauthorized event distinct from a sensor error.
- Enrollment checks occupancy before writes and only reports success after model load, one-count increase, and occupied-slot verification. There is no automatic cleanup on failure. A stored but unverified slot must be quarantined and left alone until an operator can prove which slot changed. Existing sensor slots were not inspected or modified.
- Enrollment waits remain blocking: max 30 seconds per capture plus 15 seconds for removal, approximately 75 seconds total plus processing. This pauses other loop services while enrollment runs. The supervised flow remains usable with this limitation; a cooperative redesign was not necessary to address this task.

### Roster and attendance data boundary

The user authorized replacing the existing TCSF1 positions 1 and 2 and supplied target names/template IDs. The firmware mock fixtures were updated. The SQLite roster, browser roster, fixtures outside the firmware mock, backend migration files, and production Supabase rows were not changed. Local Siham/Lina records have existing parent links and historical attendance. Overwriting their identities would attribute old attendance to Marzak/Yasser; preserving the history safely requires archiving/re-keying old identity associations and detaching the old parent links without transferring those parent records to the replacements. New Massar IDs and correct parent IDs are still missing. The configured Supabase read failed, and no live query/write was confirmed.

The requested previous-lesson PRESENT/ABSENT facts were not written. Local attendance history through 2026-11-07 does not identify the exact previous lesson occurrence for the current school session, and the remote occurrence could not be read. The firmware deliberately does not hardcode Yasser as absent: its MOCK backend returns `UNKNOWN`. A host simulation injects `ABSENT` and proves current attendance is recorded first, then warned. A server-side response for a verified occurrence is required for real behavior.

### Verification and build

- `python tests/software_simulation.py`: 28 passed. Mock/source tests cover the new mapping, one-template/two-capture flow, occupied slots, no auto-delete after failure, distinct buzzer events, current attendance despite prior absence, duplicate, unknown fingerprint, and unrecognized sensor response. The simulations do not execute ESP32 firmware.
- `npm run check`: passed (22 Node tests). A prior run exposed that two tests set a mock school date while the date-only validation still read the wall clock; the test clock now controls `todayInSchoolTimezone()` in `NODE_ENV=test`, and the second test now sets/clears its clock override explicitly. Production date validation is unchanged.
- `npm run build:pages`: passed.
- `npm run test:pages:static`: passed after changing the static test server to use an ephemeral port; port 4175 was already occupied and was left untouched.
- `npm run validate:workflows`: passed.
- Exact default compile command:

  ```powershell
  $cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
  $cfg = "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml"
  & $cli --config-file $cfg compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_identity_final_20261216" ".\SMART_CLASS_TCSF1"
  ```

  It failed before sketch compilation. Arduino CLI 1.5.1 reports access denied while traversing `%LOCALAPPDATA%\Arduino15\packages`; package setup also reports access denied creating `%LOCALAPPDATA%\Arduino15\tmp\package-*`. ACL inspection shows the sandbox principal has read/execute, not write, on Arduino15 paths. `%TEMP%` has Modify permission. The ESP32 3.3.11 platform directory exists, but the CLI cannot discover/use it in this sandbox. `packages` and `tmp` inspected as ordinary directories, not reparse points; CLI's symlink wording does not match those directory attributes. Build output in `build/smart_school_identity_final_20261216` is partial and lacks `SMART_CLASS_TCSF1.ino.bin`. Therefore this revision has no successful compile result and no flash/RAM usage figures.

No hardware tests, upload, database write, attendance mutation, fingerprint operation, or full-flash diagnostic task change occurred. The next development step is to restore normal-user Arduino15 access or point Arduino CLI at a verified local package cache, then compile this exact source revision. Separately obtain valid Massar IDs, correct parent associations, and the exact lesson occurrence before preparing/applying the guarded database migration.

## Attendance feedback and Supabase integration source review — 2026-12-16

### What was established

- `AttendanceResult` ordinals are `CONFIRMED=0`, `DUPLICATE=1`, `PENDING=2`, `REJECTED=3`, `UNAVAILABLE=4`. Earlier result 0/1 logs mean accepted/duplicate, respectively. The mock provider keeps an eight-entry RAM-only cache; it is suitable only for a simulation. Production duplicate protection uses the existing unique attendance key `(occurrence_id, student_id)` and a device/event UUID result row.
- Current attendance is committed before prior-lesson absence feedback is processed. A previous absence does not reject current attendance; the returned `previous_status` controls a separate warning after confirmation.
- The local migration and firmware define a dedicated Supabase Auth device account plus SECURITY INVOKER RPC under device-scoped RLS. The device has no teacher/direction role and uses no service-role key. The RPC writes the existing attendance schema and determines lesson/occurrence from the server timetable and Africa/Casablanca time.
- No production Supabase connectivity has been verified: local environment only has placeholders, no verified remote student IDs/mappings or device Auth account. Migration is not deployed and no production write was made.
- Direction view now listens for attendance inserts and refreshes dashboard or attendance/workflow data. Teacher and parent Realtime subscriptions pre-existed. Runtime subscription and live record refresh require authenticated backend verification.

### Verification

- Default fail-closed firmware build after the final UUID format-argument cast: exit 0; 943,260/1,310,720 bytes flash (71%), 50,168/327,680 bytes globals (15%), 277,512 free.
- Configured Supabase code-path compile after the same final source change: exit 0; 1,082,996/1,310,720 bytes flash (82%), 53,280/327,680 bytes globals (16%), 274,400 free.
- Default exact command: `arduino-cli --config-file "$env:USERPROFILE\.arduinoIDE\arduino-cli.yaml" compile --fqbn "esp32:esp32:esp32:UploadSpeed=115200" --libraries ".\build\smart_school_verification_libraries" --build-path ".\build\smart_school_attendance_final_default_20261216" ".\SMART_CLASS_TCSF1"` (invoked via installed Arduino CLI 1.5.1). Configured build used the same arguments/build path `smart_school_attendance_final_configured_20261216` and `--build-property 'compiler.cpp.extra_flags=-DSMART_DEVICE_CONFIGURED=1'`.
- Latest host simulation: 32 passed, 0 failed, including all six event classes, precise pulse duration/order, prior absence acceptance, and duplicate protection.
- `npm run check`: 23 passed, 0 failed. `npm run build:pages`, `npm run test:pages:static`, `npm run validate:workflows`: all passed. Static smoke explicitly does not exercise authenticated roles.
- Build warning: cached LiquidCrystal I2C package advertises AVR architecture while compiling ESP32; build linked successfully.

### Limits and next steps

- Both final firmware configurations compiled after the UUID variadic-argument cast. Do not upload while the board is disconnected.
- Provision a dedicated Auth user and class/device row, verify actual student UUIDs, map templates 1 and 2, provide project URL/publishable key and root CA, then deploy reviewed migration and run disposable Supabase/RLS/Realtime tests before enabling production mode.
- Firmware currently has no durable offline queue. HTTPS submission/authentication is synchronous (up to 3.5 seconds per HTTP request); enrollment capture/removal waits are also blocking. A future queue requires persistence, retry/idempotency validation, and separate pending UI semantics.
- Physical test remaining: station MAC after association, Wi-Fi reconnect, real fingerprint recognition, all buzzer/LED/LCD feedback, current lesson and previous absence behavior, duplicate scan, unavailable network behavior, and enrollment verification without deleting or overwriting occupied slots.
- No upload, physical test, fingerprint command, hardware change, production data write, or full-flash diagnostic project change occurred.

## MVP live-service audit — 2026-12-16

### Local state verified

- Current remote-tracking branch is `supabase-migration` at `a8c69e84200433a272a8ca71e8da2a4fcf314583`. GitHub Actions run 49798030257 reported success for tests, static site build, smoke checks, artifact upload, and GitHub Pages deployment. The Pages deployment does not validate a live Supabase connection.
- Local SQLite contains the two active target students with preserved IDs/positions. Siham and Lina remain separate inactive archive records with their historical attendance and original parent records. The active Marzak and Yasser rows have zero parent rows; no archive parent was reassigned.
- Local SQLite has 1 active Direction user, 20 active teacher users, and 45 parent users. The local 30-row active TCSF1 timetable references 14 distinct teacher IDs. Remote account truth is unknown, and the intended two teacher IDs cannot be identified from this local fixture alone.
- `SMART_CLASS_TCSF1/secrets.h` contains Wi-Fi values only; no device account credentials/configuration or template mappings are present. Firmware remains fail-closed (`BACKEND_MODE_MOCK=0`, `SMART_DEVICE_CONFIGURED=0`).

### Supabase connectivity diagnosis

- `.env` has non-placeholder project/API/database settings, all redacted. Project ref matches `.env`, checked-in project config, website URL and DB pooler username.
- Independent public DNS-over-HTTPS confirms the configured API host returns `NXDOMAIN` (rcode 3, no A records). This is not a local resolver-only failure.
- Initial Postgres error was caused by the checker treating a local CA file path as certificate contents. Corrected that: the configured CA path exists and contains Supabase Root 2021 CA. Downloaded the public CA from Supabase's distribution and verified SHA-256 fingerprint equals the root in the pooler's presented chain. With `rejectUnauthorized:true`, Postgres TLS succeeded, then pooler returned `XX000 (ENOTFOUND) tenant/user postgres.<configured-ref> not found`.
- No database query ran after authentication; there was no remote roster, policy, migration, timetable, attendance, or parent-link read. No auth request, data write, migration, account creation, or attendance submission was attempted. No certificate verification was weakened.

### Acceptance test status

- Device firmware compiles in default and Supabase-path configurations (recorded in prior build logs); the device account is not configured and the backend endpoint is unavailable.
- Direction/teacher/parent pages have source-level attendance Realtime support, and Direction refresh wiring was added in the prior commit. Only CI static/page checks were confirmed; no authenticated live subscription was possible.
- The current firmware RPC path uses the server timetable and occurrence logic, and the migration source defines duplicate/idempotency guards. These are not deployed or run against the remote database.
- Full test steps 1–11 were **not** performed: no live Supabase write, no successful display check, no teacher or parent account session check, no live Realtime delivery, and no physical scan. Do not claim the MVP acceptance test or production integration passed.

### Required unblock

- Restore the Supabase project at the configured ref or configure an active project URL/ref with its matching pooler credentials. Then verify actual remote student IDs, parent relationships and staff accounts; provision a least-privilege device Auth identity and template mappings; deploy the reviewed migration; run disposable authenticated/RLS/Realtime/idempotency tests; and complete the two physical student scans when the board is available.
- Before linking parent access, provide/verify actual parent account IDs for the two active replacement students. The existing archived parent accounts must remain with archived students unless verified. Identify the intended two teacher account IDs if only two should receive TCSF1 access.
- No production data, account or firmware was changed during this audit. The ESP32 remains disconnected.
