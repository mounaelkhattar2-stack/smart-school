# SMART SCHOOL fingerprint attendance API

## Implemented in this branch

The device uses a dedicated Supabase Auth account and the existing REST RPC gateway. It does not use an Edge Function, service-role key, teacher JWT, or administrator JWT on attendance requests.

1. The ESP32 signs in at `/auth/v1/token?grant_type=password` using a dedicated device account and the project's publishable API key.
2. It calls `/rest/v1/rpc/device_submit_fingerprint_attendance` with its device ID, matched sensor template ID, and UUIDv4 event ID, using the device account's short-lived access token.
3. The SQL function is `SECURITY INVOKER`; its queries and inserts run under the authenticated device account's RLS policies. It verifies that `auth.uid()` is attached to the active device, checks device class scope and the server-side template mapping, resolves the active lesson from `lessons` using Africa/Casablanca server time, and writes to the existing `lesson_occurrences`, `attendance`, and `device_scan_events` tables.
4. Supabase Auth verifies the device password. The auth user must have no `profiles` row and therefore has no teacher/direction role. The existing teacher-only `submit_attendance` RPC is unchanged and rejects this account.
5. The existing unique `(occurrence_id, student_id)` key prevents duplicate attendance even when separate scans have different event IDs. `device_scan_events` stores the request result so retries with the same device/event UUID return the original response.

RLS policies scope the device user to its own registry row, class timetable, mapped student(s), corresponding attendance, previous-session status, and own scan events. Mapping and scan tables have no anon access. The migration does not create remote student mappings or auth users because actual remote IDs were unavailable.

## Result and feedback contract

`CONFIRMED` is returned only after the database transaction inserts attendance. `ALREADY_RECORDED` is returned when the existing occurrence/student row is found. `REJECTED` covers inactive/missing mappings or no unique active lesson. Network, authentication, TLS, and backend errors are reported as unavailable. Previous-session status is returned separately; a prior absence does not block the new PRESENT attendance, but the row is marked for Direction review and the device plays acceptance first, pauses, then plays the warning.

There is no durable offline queue. No PENDING result is returned by the RPC. Firmware only plays the three-short pending pattern if a future provider returns `PENDING` together with `durably_queued:true`; current offline failures use the three-long error pattern and make no saved/confirmed claim.

The teacher and parent pages already subscribe to Supabase Realtime. Direction now subscribes to attendance inserts and refreshes its dashboard or attendance/workflow views when a row arrives. Static checks confirm the listener and refresh routes are wired; authenticated live delivery has not been observed against the live project in this environment.

## Not deployed or production-verified

The ignored local `.env` contains configured API and database settings, and `SMART_CLASS_TCSF1/secrets.h` contains Wi-Fi credentials. However, the configured project API hostname currently returns public DNS `NXDOMAIN`. The database pooler presents a Supabase certificate chain; after verifying TLS with the published Supabase root CA (fingerprint matched), it rejects the configured project tenant/user as not found. No database query was run, so remote student IDs, parent links, RPC/migration state and policies could not be confirmed. The migration has not been applied, the device Auth user/mappings are not provisioned locally, no production attendance write was made, and no live website refresh was tested. The ESP32 is disconnected and firmware has not been uploaded.

## Provisioning before enabling the device

1. Verify the live active student UUIDs for Mohamed Amine Marzak (TCSF1 position 1) and Yasser (position 2). Local SQLite IDs are not evidence of remote Supabase IDs.
2. Create a dedicated Supabase Auth user for the ESP32 with a random password (at least 32 random bytes), and do not create a `profiles` row for it. Keep sign-up disabled. The Auth password is hashed by Supabase Auth; store the raw value only in ignored local `SMART_CLASS_TCSF1/secrets.h`.
3. Set the corresponding `registered_devices.auth_user_id` and verified TCSF1 `class_id`; ensure `active=true` and `revoked_at IS NULL`.
4. Insert mappings for template IDs 1 and 2 to the verified student UUIDs. Confirm mapping rows match the device's class. Do not infer IDs from display names or local SQLite.
5. Copy the project's publishable key and verified TLS root CA into ignored local secrets. Set `SMART_DEVICE_CONFIGURED=1` only after all remote records are ready. Never use `setInsecure()`.
6. Apply the reviewed migration and run disposable tests for confirmed writes, event retries, separate-scan duplicates, revoked accounts/devices, wrong templates, inactive students, no active/ambiguous lesson, previous absence, and website realtime. Then run physical testing on the connected device.

## Files

- `supabase/migrations/20261216000100_fingerprint_device_attendance.sql` — RLS, device mapping, idempotency, and invoker RPC.
- `SMART_CLASS_TCSF1/backend_manager.cpp` — Supabase Auth sign-in and authenticated REST RPC client.
- `SMART_CLASS_TCSF1/secrets.example.h` — placeholders only; populated local `secrets.h` is ignored.
