# SMART SCHOOL integration audit

Date: 2026-12-19

## Current result

The source integration is prepared and both ESP32 firmware configurations compile. Production attendance is not enabled from this workspace because the reviewed database hardening proposal has not been applied, the Edge Function has not been deployed, and no device account or fingerprint mapping exists in the live database.

## Live read-only audit

The Supabase database was reached through the configured TLS connection and inspected in a read-only transaction. No remote rows were changed.

- PostgreSQL: 17.11
- Students: 54; active TCSF1 students: 10
- Parents: 50
- Teachers: 21
- Classes: 5
- Lessons: 271; active TCSF1 lessons: 30
- Lesson occurrences: 120
- Attendance rows: 1,200
- Registered devices: 0
- Device scan events: 0
- Fingerprint mappings: 0
- Attendance is in the Supabase Realtime publication
- The hosted project still contains the older `device_submit_fingerprint_attendance` invoker RPC

The existing live device policies currently permit direct authenticated device writes on more tables than the new Edge path needs. The SQL hardening proposal is therefore kept separate and unapplied for review.

## Firmware changes

- Added a durable 32-event NVS queue. A scan is queued before network submission and is removed only after a matching durable server receipt.
- Added authenticated UTC synchronization and scan timestamps.
- Moved the production request target to `device-attendance` Edge Function format.
- Kept device identity authorization on the server. A sensor template ID is never treated as a local student identity.
- Added held-finger latching to prevent repeated events from one continuous scan.
- Preserved fail-closed behavior when queue storage, clock trust, TLS, authentication, or backend confirmation is unavailable.
- Replaced the unsafe HTTP payload cast with `HTTPClient::POST(String(body))`.

## Web changes

- Direction dashboard attendance totals now use exact server-side counts.
- Direction refreshes on attendance Realtime inserts.
- Teacher attendance refresh ignores rows from another Casablanca school date.
- Existing teacher and parent Realtime subscriptions remain in place.

## Build evidence

Both commands completed successfully with the installed ESP32 Arduino platform:

- Configured build (`SMART_DEVICE_CONFIGURED=1`): 983,321 bytes flash, 56,268 bytes globals.
- Default fail-closed build: 963,194 bytes flash, 55,268 bytes globals.

The ESP32 was not uploaded, erased, or changed. No runtime or hardware test was run.

## Files prepared for production review

- `supabase/functions/device-attendance/index.ts`
- `supabase/proposals/device_attendance_edge.sql`
- `supabase/config.toml`
- `SMART_CLASS_TCSF1/attendance_queue.cpp`
- `SMART_CLASS_TCSF1/attendance_queue.h`
- `tools/audit-device-readiness.mjs`

## Remaining authorized steps

1. Review and explicitly authorize applying `supabase/proposals/device_attendance_edge.sql`.
2. Deploy the Edge Function and provision one dedicated device Auth identity.
3. Register the device and insert verified TCSF1 template mappings using remote student IDs.
4. Say `TEST` and connect the ESP32 before any physical or end-to-end verification.
