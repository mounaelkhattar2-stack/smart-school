# SMART SCHOOL fingerprint pilot

This document describes the local implementation contract for the first real
fingerprint pilot in class `TCSF1`.

The pilot contains the existing stable records for two students. Each student
uses one physical finger and receives five separately enrolled AS608 templates.
The five templates all point to the same `student_id`. A template slot is never
used as a student identity by itself.

The two pilot students are listed server-side in `fingerprint_pilot_students`
(migration `20261220000600`). That table starts empty and is populated only with
stable IDs verified against live Supabase, never from a display name or a local
SQLite row. `pilot_template_limit(student_id)` returns 0 for any student not on
the list, so `start` answers `STUDENT_NOT_ALLOWED`, `claim` hands out no work, and
`complete`/`resolve` refuse to write a mapping. While the table is empty every
enrollment is refused, which is the intended fail-closed state.

## Enrollment sequence

1. Direction opens the existing student drawer for an active `TCSF1` student.
2. The drawer reads the authenticated `latest` response for that stable student ID.
3. The ESP32 claims one request, captures the same finger twice, stores one available sensor slot, verifies it, and reports the slot number.
4. The backend inserts one mapping for the stable student ID. Existing active mappings and occupied slots are preserved and cause a review state.
5. Direction repeats the operation until the server reports five active templates for that student.

The backend's `template_count` is the authoritative number of active, non-revoked mappings for the student across devices. The dashboard uses this value for progress and checks a fresh `latest` response before creating each request. The server also refuses a new request at the pilot limit (five for the two pilot students) and enforces the same limit when a mapping is written. Browser storage does not supply enrollment progress or decide whether another enrollment can start. The drawer restores its request state through the authenticated latest response. A completed fallback from a different device contributes to the count, and its slot is not treated as a slot on the configured TCSF1 device.

## Attendance sequence

The device recognizes a sensor slot and sends the slot with an event UUID to the authenticated device Edge Function. The backend resolves the slot through `fingerprint_template_mappings`, checks the current TCSF1 lesson and student status, and records attendance against the existing stable `student_id`.

The current Direction dashboard refreshes its existing attendance summary through the authenticated data path and realtime subscription. Its payload/renderer provides aggregate counts and recent absence rows, but it does not provide a source-labelled recent confirmed fingerprint event with the resolved student ID, name, status, and time together. No separate recent fingerprint feed has been added. The website does not infer an identity from a sensor slot or fabricate attendance details.

## Review states

`TEMPLATE_STATE_UNCERTAIN`, `MAPPING_CONFLICT`, and `SLOT_MAPPING_MISMATCH` require
Direction review. The dashboard hides the retry action while the review is open
and provides the existing resolution flow. Operators must inspect the sensor and
record whether the stored slot was mapped, removed, or verified free before
another enrollment request is accepted for that terminal. `SLOT_MAPPING_MISMATCH`
comes from a pre-write comparison of the sensor occupancy bitmap with the server
mapping list and carries no slot; a failed mapping refresh is treated as unknown
(`SLOT_CHECK_UNAVAILABLE`), returns the request to `CLAIMED`, and opens no
review because nothing was written.

Because an open review blocks the whole terminal, the home dashboard lists the
open reviews for the configured device through the Direction-only `reviews`
action. Each row opens that student's drawer, where the resolution form lives,
so an operator no longer has to guess which student caused the block.

## Source ownership

- Browser behavior is in `public/app.js` and the presentation rules are in
  `public/admin.css`.
- Device state and AS608 operations are in `SMART_CLASS_TCSF1/`.
- Enrollment RPCs and the Edge Function are under `supabase/`.
- The website never receives biometric data or device credentials.

This file records the local source contract. It does not claim that the
firmware has been uploaded, that a physical sensor has been operated, that a
Supabase migration has been applied, or that a live attendance scan has been
verified.
