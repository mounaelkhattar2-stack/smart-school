# SMART SCHOOL fingerprint attendance API

## Prepared production path

The firmware is prepared to use the `device-attendance` Supabase Edge Function with a dedicated Auth account. It sends a device ID, UUID event ID, matched sensor template ID, UTC scan timestamp, and the configuration UUID received from the authenticated time response. The Edge Function validates the JWT, confirms the device registry row belongs to that Auth user, rejects users with a school profile, and delegates the attendance transaction to the service-side SQL function.

The service transaction is in `supabase/proposals/device_attendance_edge.sql`. It is a review proposal and has not been applied to the live database. The proposal adds the scanned timestamp, closes direct device writes, preserves event idempotency, resolves the template mapping on the server, validates the active Casablanca lesson, and records attendance only after the transaction succeeds.

## Firmware behavior

The terminal stores each scan in a persistent NVS queue before attempting delivery. It retries queued events after reconnecting and acknowledges an event only after the response contains the same event ID and a durable server receipt. Permanent rejection is moved to a visible quarantine slot so later events can continue. An operator can recover one quarantined event with the two-step serial commands RECOVER <event_uuid> and CONFIRM RECOVER <event_uuid>; the event is retained and retried, never silently deleted. Old queue bytes are preserved under legacy_state during a format migration. The terminal does not claim `CONFIRMED` for a network-only response.

The terminal obtains UTC from the authenticated backend and uses the last trusted UTC value for scan timestamps. It fails closed if there is no trusted clock, no TLS trust anchor, no device authentication, or no server confirmation.

## Current live state

A read-only audit on December 19, 2026 reached the database. The live project has 0 registered devices, 0 device scan events, and 0 fingerprint mappings. The older `device_submit_fingerprint_attendance` invoker RPC and its direct device policies still exist. The new Edge Function and hardening proposal are local source only; they have not been deployed or applied.

## Provisioning sequence after authorization

1. Apply the reviewed SQL proposal.
2. Deploy `supabase/functions/device-attendance` with JWT verification enabled.
3. Create one dedicated device Auth user and keep it out of `profiles`.
4. Register the device with its verified TCSF1 class.
5. Insert template mappings using verified remote student UUIDs.
6. Build with `SMART_DEVICE_CONFIGURED=1`, then run physical tests only after the user explicitly says `TEST`.

No service-role key is stored in firmware or the public website. The firmware uses only the publishable key and its dedicated device Auth credentials from ignored local secrets.


## Configuration version

Mapping, class timetable, and active roster changes rotate registered_devices.configuration_version. A device must synchronize time before it can queue a scan, and each queued event carries that UUID. The service rejects an old version for review instead of reinterpreting the template as a new student.`n