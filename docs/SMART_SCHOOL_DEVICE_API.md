# SMART SCHOOL fingerprint attendance API

## Prepared production path

The firmware is prepared to use the `device-attendance` Supabase Edge Function with a dedicated Auth account. It sends a device ID, UUID event ID, matched sensor template ID, UTC scan timestamp, and the configuration UUID received from the authenticated time response. The Edge Function validates the JWT, confirms the device registry row belongs to that Auth user, rejects users with a school profile, and delegates the attendance transaction to the service-side SQL function.

The service transaction is in `supabase/proposals/device_attendance_edge.sql`. It is a review proposal and has not been applied to the live database. The proposal adds the scanned timestamp, closes direct device writes, preserves event idempotency, resolves the template mapping on the server, validates the active Casablanca lesson, and records attendance only after the transaction succeeds.

## Firmware behavior

The terminal stores each scan in a persistent NVS queue before attempting delivery. It retries queued events after reconnecting and acknowledges an event only after the response contains the same event ID and a durable server receipt. Permanent rejection is moved to a visible quarantine slot so later events can continue. Operators can archive, restore, and export quarantined events using the procedure in [Queue recovery](SMART_SCHOOL_QUEUE_RECOVERY.md). Unrecognized queue formats remain in their original storage and block attendance. The terminal does not claim `CONFIRMED` for a network-only response.

The terminal obtains UTC from the authenticated backend and uses the last trusted UTC value for scan timestamps. It fails closed if there is no trusted clock, no TLS trust anchor, no device authentication, or no server confirmation.

## Historical live-state observation

The December 19, 2026 report recorded 0 registered devices, 0 device scan events and 0 fingerprint mappings. It also recorded the older `device_submit_fingerprint_attendance` RPC. The current hosted state has not been verified in this pass.

## Provisioning sequence after authorization

1. Apply the reviewed SQL proposal.
2. Deploy `supabase/functions/device-attendance` with JWT verification enabled.
3. Create one dedicated device Auth user and keep it out of `profiles`.
4. Register the device with its verified TCSF1 class.
5. Use the exact verified student identifier. The local school schema defines student_id as text.
6. Build with `SMART_DEVICE_CONFIGURED=1`, then run physical tests only after the user explicitly says `TEST`.

No service-role key is stored in firmware or the public website. The firmware uses only the publishable key and its dedicated device Auth credentials from ignored local secrets.


## Configuration version

Mapping, class timetable, and active roster changes rotate registered_devices.configuration_version. A device must synchronize time before it can queue a scan, and each queued event carries that UUID. The service rejects an old version for review instead of reinterpreting the template as a new student.

## AS608 enrollment path

Enrollment is server-mediated. The sensor remains the only place where captures and templates exist; the database stores only a slot number and the student it belongs to.

The `fingerprint-enrollment` Edge Function requires a JWT (`verify_jwt = true`) and accepts exactly these actions, with no other fields:

| Action | Caller | Fields | Purpose |
| --- | --- | --- | --- |
| `start` | Direction | `device_id`, `student_id` | Queue one enrollment request for the device (10 minute window). |
| `latest` | Direction | `device_id`, `student_id` | Server-authoritative current state for one student. |
| `reviews` | Direction | `device_id` | Open operator reviews on this device, so a blocked terminal is visible without guessing the student. |
| `status` | Direction | `request_id` | State of a request the caller created. |
| `resolve` | Direction | `review_id`, `resolution`, `notes` | Close one operator review. |
| `claim` | Device | `device_id` | Take the queued request, or re-confirm the current one. |
| `list_mappings` | Device | `device_id` | Active `template_id`s mapped to this device, for sensor/server reconciliation. |
| `check_duplicate` | Device | `device_id`, `request_id`, `template_id` | Verify that an occupied sensor slot already maps to the student in the claimed request. |
| `complete` | Device | `device_id`, `request_id`, `template_id` | Report the sensor slot that now holds the template. |
| `fail` | Device | `device_id`, `request_id`, `failure_code` | Report a failure that stored nothing usable. |

Direction actions require an `ACTIVE` `DIRECTION` profile. Device actions require the caller's Auth user to own an active `registered_devices` row and to have no school profile. No action returns Massar identifiers or biometric data. `reviews` is the only action that returns a student name, and only to an `ACTIVE` `DIRECTION` caller, because a review row is useless to an operator without knowing whose enrollment is stuck.

### Why `reviews` exists

An open review blocks the entire terminal, not just one student. Before `reviews`, an operator could only discover a blocked device by opening the drawer of the student who happened to cause it. `reviews` lists the `OPEN` rows for the configured device with the stable `student_id`, the failure code, the optional `template_id` (null when the slot is unknown), and the opening time. The dashboard renders it as a panel on the home view and each row opens that student's drawer, where the existing resolution form lives. The list is read-only; resolution still goes through `resolve` and the `service_resolve_fingerprint_enrollment_review` lock order.

### Why `latest` exists

The device migration revokes every direct read grant on `fingerprint_template_mappings` and `fingerprint_enrollment_requests`, so the dashboard cannot read enrollment state from a table. It used to remember the request UUID in `sessionStorage`, which lost all visibility after a new session, a cleared cache, or another operator's browser. `latest` calls `service_get_latest_fingerprint_enrollment` and returns the durable answer: an active mapping (`COMPLETED`), an open operator review, the newest request, or `NONE`.

Every successful `latest` response includes `template_count`, `max_templates` (the pilot allowlist limit, 5 for the two pilot students), `templates_remaining`, and `pilot_allowed`. `template_count` is the count of active, non-revoked mappings for the stable `student_id` across all devices. The dashboard must use this server count for enrollment eligibility. On `NONE`, the count is zero and the remaining number of templates is the limit. `pilot_allowed` is `false` for a student outside the two-student allowlist, who may not be enrolled at all. If an active mapping exists but no request is present for this device, the response can identify the latest mapping slot from another device, so the dashboard should use the count for eligibility and avoid treating that slot as a mapping on the current device.

### Template limit and duplicate check

The pilot allows up to five active fingerprint mappings per stable student ID across devices, and the exact cap comes from `fingerprint_pilot_students.max_templates`. `start` returns `MAX_TEMPLATES_REACHED` when the student already has that many active mappings. `complete` checks the limit again before inserting, and a database trigger enforces the same cap for concurrent or alternate writes. A `latest` response with COMPLETED status reports the selected mapping's actual `device_id` and `template_id`; template slots are local to a device.

The server, not the client, owns the cap. `max_templates` comes from the pilot allowlist and `template_count` from active mappings; the firmware and the dashboard must both display and enforce the returned values rather than assuming five.

### Two-student pilot allowlist

Migration `20261220000600` adds `fingerprint_pilot_students`, which lists the only students who may be enrolled. It starts empty. `pilot_template_limit(student_id)` returns 0 for any student not on the list, so `start` returns `STUDENT_NOT_ALLOWED` (HTTP 403 `STUDENT_NOT_IN_PILOT`), `claim` refuses to hand out work, and `complete`/`resolve` refuse to write a mapping. Populate it only with stable IDs verified against live Supabase, never from a display name or a local SQLite row. While it is empty every enrollment is refused, which is the intended fail-closed state.

### Sensor/server slot reconciliation

`list_mappings` returns only the `template_id`s of active mappings on the authorized device. The firmware `LIST` command reads the AS608 occupancy bitmap and compares it with that list. If the refresh fails, the firmware treats the server state as unknown and must not read it as "no mappings". A real disagreement (an occupied sensor slot with no server mapping, or a server mapping whose sensor slot is empty) is `SLOT_MAPPING_MISMATCH`: the firmware stops before writing and reports it through `fail` so the server opens a review with a null slot. Because nothing was stored, the operator resolves it by inspecting the sensor.

### Same-finger duplicate authorization

When the sensor finds an occupied slot during enrollment, the device can call `check_duplicate` with the exact claimed `request_id` and `template_id`. The server returns `ALLOW_DUPLICATE` only if that active slot on the authorized device already maps to the request's same stable student ID and the student has between one and `max_templates - 1` active mappings. The response echoes the request and template IDs plus the count and limit. Other ownership cases return `FINGERPRINT_EXISTS`, a student already at the limit returns `MAX_TEMPLATES_REACHED`, and stale or unclaimed requests cannot be approved. The device must compare the returned IDs with the values it sent before treating the result as a same-student duplicate. This path does not create or change a mapping.

### Operator review

`TEMPLATE_STATE_UNCERTAIN` means the sensor may already hold a template that is not mapped. `MAPPING_CONFLICT` means the server refused to map a slot the sensor already stored. `STUDENT_UNAVAILABLE` means the student became inactive or moved outside the device class after the sensor stored the slot. `SLOT_MAPPING_MISMATCH` means the sensor occupancy bitmap and the server mapping list disagree before any write. Each outcome opens a row in `fingerprint_enrollment_reviews` and blocks the whole terminal: `claim` and `start` both refuse work until Direction resolves the review.

When the firmware can identify the stored slot, it reports the outcome through `complete`, and the review keeps that exact `template_id`. If the sensor write outcome is uncertain and the firmware cannot identify a slot, it reports `fail` with `TEMPLATE_STATE_UNCERTAIN`. The server opens a durable review with `template_id: null`, including when the claimed request has expired or otherwise closed. If that same request is already `COMPLETED` and an active exact mapping for that device, student, and template exists, the server instead returns `ALREADY_ENROLLED` with the matching request ID, `request_status: COMPLETED`, and the completed `template_id`. The terminal accepts this receipt only when all three values are valid, clears the pending failure, and reports the confirmed template ID as enrolled. The terminal persists an unknown-slot review as `REVIEW_REQUIRED` with local `template_id` 0. An unknown-slot review cannot be resolved as `TEMPLATE_MAPPED`; Direction must document `TEMPLATE_REMOVED` or `SENSOR_VERIFIED_FREE` after checking the sensor. Repeated authenticated failure reports return the existing review receipt rather than creating duplicate reviews.

For ordinary `fail` codes, the server acknowledges `FAILED`, or returns a closed-request receipt when the request is already expired, failed, or completed. The terminal clears the pending failure only after a matching request receipt confirms that state. This prevents an ordinary failure from retrying forever while keeping uncertain sensor storage blocked for Direction.

| Resolution | Meaning | Notes |
| --- | --- | --- |
| `TEMPLATE_MAPPED` | The stored slot belongs to this student; create the mapping now. | Optional |
| `TEMPLATE_REMOVED` | The slot was deleted from the sensor in the serial console. | Required |
| `SENSOR_VERIFIED_FREE` | The sensor was inspected and holds no orphan template. | Required |

Each resolution is single-use, requires the `ACTIVE` Direction profile that resolves it, and writes `FINGERPRINT_ENROLLMENT_REVIEW_RESOLVED` to `audit_log`. A device that is blocked by a review keeps the sensor untouched and shows `VOIR DIRECTION` on the LCD.

### Device state machine

The terminal persists its enrollment phase in NVS namespace `backend_enroll` with a magic value and checksum. An unreadable or invalid record blocks enrollment instead of guessing.

`NONE` → `CLAIMED` (server gave a request UUID) → `SENSOR_ACTIVE` (written before the sensor is touched) → `COMPLETE_PENDING` (slot stored and verified) or `FAILURE_PENDING` → `NONE` after the server acknowledges a failure, or `REVIEW_REQUIRED` after the server acknowledges a durable review. An unknown-slot review uses local template ID 0. `REVIEW_REQUIRED` is terminal until an operator acts; `STORAGE_BLOCKED` means NVS failed and nothing may be enrolled.

Before touching the sensor the firmware re-calls `claim`. If the request expired, was replaced, or the terminal is review-blocked, the local state is cleared and the capture never starts, so a template cannot be written that the server would refuse to map.

Polling cadence is 6.5 s for the device. The dashboard polls `latest` every 2.5 s while the drawer stays open and stops when the student reaches `COMPLETED`, `FAILED`, or `EXPIRED`.

