# SMART SCHOOL enrollment — local implementation checkpoint (Dec 21, 2026)

Scope: local implementation only. No test, simulation, validation suite, hardware
interaction, firmware upload, SQL execution, deployment, publication, commit, or
push was performed. Builds are compile-only. Everything below is unverified at
runtime by design; nothing here is a "fully verified" integration.

## Pilot contract

Two students only, Mohamed Amin and Yasser, in class TCSF1. Each student enrolls
one finger, up to five templates, ten templates total, each set mapped to that
student's single stable ID. The server owns the count and the cap; the device and
the dashboard only display what the server returns.

## What was completed in this pass

### 1. Server-authoritative enrollment recovery

The device-attendance migration revokes every direct read grant on
`fingerprint_template_mappings` and `fingerprint_enrollment_requests`, so the
Direction drawer could only remember state in `sessionStorage`. A new browser, a
cleared cache, or another operator lost sight of an enrollment that still needed
a decision.

- `supabase/migrations/20261220000400_fingerprint_enrollment_recovery.sql`
  - `fingerprint_enrollment_reviews` table (OPEN/RESOLVED, resolution enum,
    notes rule, single-open-review-per-request index, RLS on, service_role only).
  - `service_get_latest_fingerprint_enrollment(uuid,text,text)` returns an open
    review first, then an active mapping, then the newest request (lazily
    expiring stale PENDING/CLAIMED rows), or `NONE`.
  - Execute granted to `service_role` only.
- `20261220000500` redefines that recovery RPC so its receipt also carries
  `pilot_allowed`, `template_count`, `max_templates`, and `templates_remaining`.

### 2. Operator review lifecycle

`supabase/migrations/20261220000500_fingerprint_enrollment_review.sql` replaces
four enrollment RPCs from `20261220000300` and adds two more:

- `start` and `claim` refuse work while any review is open on the terminal.
- `complete` opens a review for `MAPPING_CONFLICT`, an unclaimable/expired
  request, and a different slot on an already-completed request.
- `fail` opens a review only for a genuinely uncertain sensor state
  (`TEMPLATE_STATE_UNCERTAIN`, `SLOT_MAPPING_MISMATCH`) with a null slot, or maps
  a matching already-completed request to `ALREADY_ENROLLED` instead of opening a
  conflicting null-slot review.
- `service_open_fingerprint_enrollment_review` is the single writer, guarded by
  device ownership, allowed codes, and a slot range check.
- `service_resolve_fingerprint_enrollment_review` resolves exactly once,
  requires notes except for `TEMPLATE_MAPPED`, re-validates the student against
  the device class, refuses a slot that is already mapped, writes the mapping
  for `TEMPLATE_MAPPED`, and appends
  `FINGERPRINT_ENROLLMENT_REVIEW_RESOLVED` to `audit_log`.
- Lock order fixed: `resolve` reads the review, locks the device, then locks the
  review, matching the device RPCs so a resolve cannot deadlock a completion.

### 3. Five-template cap and duplicate authorization

- `enforce_fingerprint_template_limit()` trigger (before insert/update, advisory
  lock key `(1935897196,2)`) caps active templates per student at the pilot limit.
  Revoking or deactivating a mapping is always allowed.
- `check_duplicate` action: the firmware sends the exact claimed `request_id` and
  the matched `template_id`. The server answers `ALLOW_DUPLICATE` only when the
  active slot maps to the request's same student and the count is 1..limit-1.
  Any other student or an unknown mapping returns `FINGERPRINT_EXISTS`, so a
  same-finger second..fifth template proceeds but a foreign or orphan match
  stops the enrollment.
- `list_mappings` action returns only `template_ids` for active mappings on the
  authorized device. The firmware `LIST` command reconciles the sensor occupancy
  bitmap against that list and never treats a failed refresh as an empty list.
- Receipts from `start`/`claim`/`complete`/`check_duplicate` carry
  `template_count`, `max_templates`, `templates_remaining`, and
  `MAX_TEMPLATES_REACHED` is returned by `start`/`complete`/`check_duplicate` at
  the cap.

### 4. Two-student pilot allowlist (migration 00600)

`supabase/migrations/20261220000600_fingerprint_pilot_allowlist.sql`:

- `fingerprint_pilot_students` table (`student_id`, `max_templates` 1..5,
  `enabled`, `revoked_at`), RLS on, service_role only. Created **empty** on
  purpose: no ID is invented from a display name or a local SQLite row.
- `pilot_template_limit(student_id)` returns 0 for anyone outside the pilot, so
  the trigger and every RPC treat "not on the list" as "nothing may be mapped".
- `start`, `claim`, `check_duplicate`, `complete`, `fail`, and `resolve` all
  consult the allowlist. `start` returns `STUDENT_NOT_ALLOWED`; `claim` refuses
  work for a non-pilot student and, if the claim may already have reached the
  sensor, opens a review instead of silently dropping it.
- Adds `SLOT_MAPPING_MISMATCH` to the request and review failure-code checks.

### 5. Sensor/server slot reconciliation (`SLOT_MAPPING_MISMATCH`)

- `BackendManager::reconcileTemplateSlots(sensorBitmap, mismatch)` compares the
  AS608 occupancy bitmap with the server mapping list. A failed refresh returns
  "unknown", never "empty".
- `FingerprintManager::enrollFirstAvailable(..., slotCheck)` calls the slot check
  before choosing or writing a slot. `SlotCheckVerdict` separates `OK`,
  `MISMATCH`, and `UNAVAILABLE`.
- Firmware `reconcileEnrollmentSlots` returns `UNAVAILABLE` when
  `refreshMappedTemplateSlots()` fails, so the write never starts on an
  unreadable server answer.
- `SLOT_CHECK_UNAVAILABLE` returns the request to `CLAIMED`
  (`abortEnrollmentSensorStart`) so the operator can retry without opening a
  review, because nothing was written.
- `SLOT_MAPPING_MISMATCH` is reported through `fail` (null slot) and opens a
  durable review.
- `LIST` prints `SENSOR OCCUPIED; SERVER MAPPED|UNMAPPED`,
  `SERVER MAPPED; SENSOR EMPTY`, and a `RECONCILIATION:` summary.

### 6. Edge Function

`supabase/functions/fingerprint-enrollment/index.ts`:

- Actions: `start | latest | reviews | resolve | status | claim | list_mappings |
  check_duplicate | complete | fail`, with strict field allowlists.
- `list_mappings` rejects callers that have a `profiles` row, so only the device
  identity can read it.
- `STUDENT_NOT_ALLOWED` maps to `403 STUDENT_NOT_IN_PILOT`, and
  `MAX_TEMPLATES_REACHED` to `409` with the server counts.
- New `reviews` action (Direction only): lists the `OPEN` reviews for the
  configured device with the stable `student_id`, failure code, optional slot,
  and opening time, plus the student name resolved through `students`. It exists
  because an open review blocks the whole terminal and an operator could
  otherwise only find it by guessing the student.
- `reply()` no longer invents a `request_id` in error bodies; the generated
  correlation UUID moved to the `X-Request-Id` header.
- `SLOT_MAPPING_MISMATCH` is accepted as both a failure and a review code.

### 7. Direction dashboard (`public/app.js`)

- `loadFingerprintEnrollmentLatest` replaces sessionStorage-driven restore.
  The drawer always asks the server; a cached UUID is only a hint.
- Polling uses `latest` every 2.5 s instead of `status`.
- Progress is server-driven: `N/<max_templates>` from `template_count` /
  `max_templates`, not a hard-coded 5.
- `pilot_allowed === false` renders "not part of the two-student pilot" and
  hides the start button; a non-pilot student never reaches `start`.
- The home dashboard renders an "open enrollment reviews" panel from the new
  `reviews` action, so a blocked terminal is visible without knowing which
  student caused it. Each row opens that student's drawer, where the existing
  resolution form lives. The panel also refreshes when a drawer closes.
- Review states render an alert plus a resolution form; the form only offers
  `TEMPLATE_MAPPED` when the review has a real slot. Retry is hidden while a
  review is open.
- `enrollmentFailureLabel` and `enrollmentReviewRequired` cover
  `MAX_TEMPLATES_REACHED`, `STUDENT_NOT_ALLOWED`, `STUDENT_UNAVAILABLE`, and
  `SLOT_MAPPING_MISMATCH`.

### 8. Attendance source label (provenance)

`public/enseignant.js` and the student drawer attendance list in `public/app.js`
select `attendance.provenance` and label `DEVICE_SUPABASE` as "Empreinte
(terminal)" and `SAISIE_SUPABASE` as "Saisie manuelle". A corrected row shows
"Corrigée par la Direction" in the teacher view. No attendance value is altered;
the label only distinguishes a device row from a manual one.

### 9. Firmware correctness fixes (carried from the earlier pass)

- `template` keyword collision fixed (`templateField`).
- `beginEnrollment` re-confirms the claim with the server
  (`refreshEnrollmentClaim`) before touching the sensor.
- `claim` extends `expires_at` for the already-claimed request.
- A locally `REVIEW_REQUIRED` terminal probes `claim` and clears state on `NONE`
  (`REVIEW_RESOLVED`).
- A `fail` report refused with 409/404 converts to `REVIEW_REQUIRED`.
- `STORE_FAILED`/`VERIFICATION_FAILED` re-check the chosen slot
  (`lastEnrollmentSlotOccupied`) and report it through `complete`.
- LCD enrollment progress now shows `EMPREINTE n/N` from the server count/limit.

## Build results (compile only)

| Build | Result | Flash | RAM (globals) |
| --- | --- | --- | --- |
| `esp32:esp32:esp32` default (MOCK) | exit 0 | 976,678 B (74%) | 57,836 B (17%) |
| same, `-DSMART_DEVICE_CONFIGURED=1` | exit 0 | 999,245 B (76%) | 58,836 B (17%) |

Known cosmetic warning: `LiquidCrystal I2C architectures=avr`.

The Edge Function was not type-checked: no TypeScript or Deno toolchain is
installed locally. It was reviewed line by line instead. No `node --check` or
type-check was run for the web assets; that stays behind the `TEST` gate.

## Files changed in this pass

Modified:
- `SMART_CLASS_TCSF1/backend_manager.cpp`, `backend_manager.h`
- `SMART_CLASS_TCSF1/fingerprint_manager.cpp`, `fingerprint_manager.h`
- `SMART_CLASS_TCSF1/SMART_CLASS_TCSF1.ino`
- `SMART_CLASS_TCSF1/README.md`
- `public/app.js`
- `public/enseignant.js`
- `supabase/functions/fingerprint-enrollment/index.ts`
- `docs/SMART_SCHOOL_DEVICE_API.md`
- `docs/SMART_SCHOOL_FINAL_RELEASE_PLAN.md`
- `docs/SMART_SCHOOL_POST_MIGRATION_VERIFICATION.sql`
- `docs/SMART_SCHOOL_FINGERPRINT_PILOT.md`

Added:
- `supabase/migrations/20261220000400_fingerprint_enrollment_recovery.sql`
- `supabase/migrations/20261220000500_fingerprint_enrollment_review.sql`
- `supabase/migrations/20261220000600_fingerprint_pilot_allowlist.sql`
- this checkpoint file

## Migration order (not applied anywhere)

1. `20261220000100_device_attendance_edge.sql`
2. `20261220000200_restrict_rls_auto_enable.sql`
3. `20261220000300_fingerprint_enrollment.sql`
4. `20261220000400_fingerprint_enrollment_recovery.sql`
5. `20261220000500_fingerprint_enrollment_review.sql`
6. `20261220000600_fingerprint_pilot_allowlist.sql`

`00500` supersedes four RPCs from `00300`; `00600` supersedes those same RPCs
again plus the recovery RPC. Applying a later file without its predecessor fails
because the tables it references do not exist.

## Still open

- No test, simulation, or validation run has been executed against any of this.
  Everything above is unverified at runtime by design.
- The two pilot stable student IDs are **not confirmed** in live Supabase or local
  SQLite (local SQLite uses `ELV-TCSF1-01` / `ELV-TCSF1-02`). The allowlist must
  not be populated until they are verified. Until then, every `start` correctly
  returns `STUDENT_NOT_ALLOWED`.
- The "Mohamed Amin" vs local "Mohamed Amine Marzak" display-name discrepancy is
  recorded but not resolved.
- The Edge Function has not been type-checked or bundled.
- No SQL has been executed, so the new migrations are unproven against a real
  Postgres instance.
- Production is untouched: no migration applied, no function deployed, no device
  provisioned, no site published, no commit, no push.

## Live deployment update (Dec 22, 2026)

- **Sixth-template refusal finished (`SMART_CLASS_TCSF1/`):**
  - `readBoundedCountField` accepts `0..127` so an over-cap `template_count` never leaves a request stuck at `CLAIMED`.
  - `syncEnrollment` handles `templateCount >= maxTemplates` immediately on claim (`EnrollmentSyncEvent::MAX_TEMPLATES_REFUSED`), transitioning straight to `FAILURE_PENDING` (`MAX_TEMPLATES_REACHED`) instead of waiting in `CLAIMED`, showing LCD `MAX TEMPLATES <count>/<limit>` / `AUCUN 6E GABARIT` and a clear Serial message.
  - `beginEnrollment` fallback shortened to `MAX TEMPLATES` (no truncation) and sets warning LED on `AT_TEMPLATE_LIMIT`.
- **Tests verified (all passing):**
  - `npm.cmd run check`: 25/25 PASS
  - `npm.cmd run check:ui:static`: 8/8 PASS
  - `npm.cmd run validate:workflows`: PASS (`pages.yml`)
  - `npm.cmd run build:pages` + `npm.cmd run test:pages:static`: PASS
  - `node --check public/*.js`: 8/8 PASS
  - `python tests/software_simulation.py`: 33/33 PASS (including new `test_sixth_template_refusal_contract`)
  - `python tests/test_queue_recovery.py`: 6/6 PASS
- **Live Supabase (`dnkaxkxncgnrgijrmstx`) backup, migrations, Edge Functions, RLS:**
  - Verified backup saved locally (git-ignored): `data/backups/supabase-public-2026-12-22T12-16-55.828Z-e255be8d.json` (31 tables, 2167 rows, SHA-256 `82986ce27217bd583de61ad5d8c880dd60b802f34ef21a215618103bd9e341a3`).
  - Applied all 6 migrations transactionally: `20261220000100` through `20261220000600`.
  - Deployed via cloud bundler (`--use-api`): `device-attendance` (`verify_jwt=true`), `fingerprint-enrollment` v2 (`verify_jwt=true`, fixed HTTP 204 CORS preflight body bug), `parent-register-request` v3 (`verify_jwt=false`).
  - Live checks passed: `fingerprint-enrollment` `OPTIONS` returns `204` with `ACAO: https://mounaelkhattar2-stack.github.io`; unauthenticated `POST` returns `401` on both device functions; `service_start_fingerprint_enrollment` fails closed with `STUDENT_NOT_ALLOWED`.
  - Live GitHub Pages verified (`https://mounaelkhattar2-stack.github.io/smart-school/`): `/`, `/admin/`, `/teacher/`, `/parent/`, `/app.js`, `/enseignant.js`, `/parent.js`, `/supabase-config.js` all return HTTP `200` with new enrollment/cap/provenance code.
  - `docs/SMART_SCHOOL_POST_MIGRATION_VERIFICATION.sql`: 26/26 PASS (fixed quoted `private."current_role"` check).
  - `tools/test-supabase-rls-db.mjs`: 11/11 PASS (PARENT, TEACHER, DIRECTION, private storage). All public tables have RLS enabled.
  - `fingerprint_pilot_students` remains **0 rows** (fail-closed) awaiting owner confirmation of live IDs.
- **Device provisioned (`ESP32-TCSF1-DEV-01`):**
  - Dedicated Auth user `2a54ed67-01b3-45a2-a96d-294d9fd14a44` (no `profiles` row) registered in `public.registered_devices` for class `TCSF1`.
  - TLS root CA verified against `dnkaxkxncgnrgijrmstx.supabase.co` over TLSv1.3: **Google Trust Services `GTS Root R4`** (NOT `prod-ca-2021.crt`).
  - Ignored `SMART_CLASS_TCSF1/secrets.h` populated (`SMART_DEVICE_CONFIGURED 1`, Wi-Fi preserved).
  - Configured firmware compiled cleanly (exit 0): flash `1,132,776 B (86%)`, RAM `59,840 B (18%)`, artifact `build/smart_school_configured_live_20261222`.
  - Live device Edge Function checks passed: `time` (200), `claim` (200 `NONE`), `list_mappings` (200 `[]`).
- **Live TCSF1 pilot candidates (awaiting owner confirmation — NOT inserted into allowlist):**
  - `ELV-TCSF1-01` — `Mohamed Amin` (class `TCSF1`, #1, `Actif`)
  - `ELV-TCSF1-02` — `Yasser` (class `TCSF1`, #2, `Actif`)
- **Remaining physical steps (require owner):**
  1. Confirm those two exact student IDs for `fingerprint_pilot_students` (`max_templates = 5`).
  2. Plug in the ESP32 board (CP210x previously `COM5`, currently disconnected) for firmware upload.
  3. Run physical enrollment (one finger each, 5 templates each) and full E2E chain test (duplicates, 6th attempt, wrong finger, Wi-Fi off then back on).
  4. Today's (`Mardi`, 2026-12-22) TCSF1 active attendance windows (Africa/Casablanca): `14:00–15:00`, `15:00–16:00`, `16:00–17:00`, `17:00–18:00`.

- **Live pilot & ESP32 status (2026-12-22 14:57 Casablanca — owner unplugged USB to leave for school):**
  - `fingerprint_pilot_students` populated with ONLY `ELV-TCSF1-01` (Mohamed Amin) and `ELV-TCSF1-02` (Yasser), `max_templates=5`, `enabled=true`. Confirmed `ELV-TCSF1-03` still returns `STUDENT_NOT_ALLOWED`.
  - Fixed real-hardware first-boot bug (`db37a7a`): `prefs.begin("backend_enroll", false)` creates the empty namespace on a brand-new ESP32 (previously `true` returned `false` and locked enrollment in `STORAGE_BLOCKED`). HTTP TLS timeouts bumped to 5s/8s.
  - One-time owner-authorized AS608 clear run (`templates=0`), production firmware re-flashed cleanly to `COM5` (`MAC fc:b4:67:f5:fe:64`).
  - **`ELV-TCSF1-01` (Mohamed Amin) is 5/5 COMPLETE:** AS608 slots `1, 2, 3, 4, 5` mapped & reconciled in Supabase (`LIST` matched 5/5).
  - **`ELV-TCSF1-02` (Yasser) currently has 1/5 mapped:** AS608 slot `6` completed (`2026-12-22T13:54`) before owner unplugged to skip Yasser. **ACTION NEEDED NEXT SESSION:** Confirm whether slot 6 holds Yasser's finger or the owner's finger before continuing Yasser's `2/5`–`5/5`.
  - **Live failure/review proofs passed:** `FINGER_MISMATCH`, `SAME_FINGER_NOT_RECOGNIZED`, and `TEMPLATE_STATE_UNCERTAIN` review opened after reset and cleanly resolved (`SENSOR_VERIFIED_FREE`).
  - **Live 6th-template refusal passed:** DB trigger raised `23514: A student cannot have more than 5 active fingerprint templates`; `service_start_fingerprint_enrollment` returned `MAX_TEMPLATES_REACHED` (`5/5`); `latest` reports `templates_remaining: 0`.
  - **Live `device-attendance` proof:** Real ESP32 scans reached `public.device_scan_events` (slots 1/2/3 returned `NO_ACTIVE_LESSON` prior to 14:00 UTC; slot 6 returned `UNKNOWN_TEMPLATE` prior to mapping completion). Rolled-back Postgres transaction proof passed 6/6: `CONFIRMED` (`DEVICE_SUPABASE`), replay idempotency (`same_att: true`), duplicate same student (`ALREADY_RECORDED`), unknown slot (`UNKNOWN_TEMPLATE`), stale config (`CONFIGURATION_CHANGED_REVIEW`), and 6th-template trigger (`23514`).
  - **All automated suites & live website checks passed:** `npm.cmd run check` (25/25), `check:ui:static` (8/8), `python tests/software_simulation.py` (33/33), `python tests/test_queue_recovery.py` (6/6), `tools/test-supabase-rls-db.mjs` (11/11), `docs/SMART_SCHOOL_POST_MIGRATION_VERIFICATION.sql` (26/26). Live GitHub Pages Chromium check (`390px` mobile & `1365px` desktop) passed 10/10 across `/`, `/admin/`, `/teacher/`, `/parent/`, `/change-password/` with 0 errors and 0 overflow; CORS preflight returns `204/200` with `ACAO: https://mounaelkhattar2-stack.github.io`.
  - **Still to prove physically on next plug-in:** (1) Confirm ownership of AS608 slot 6 (`ELV-TCSF1-02`), (2) finish Yasser `2/5`–`5/5`, (3) run real finger → ESP32 → Supabase → live website check during an active TCSF1 lesson window (`14:00–18:00` UTC), including Wi-Fi off then back on and LCD nibble/wiring stability check (garbled LCD chars observed once before reset).
  - **Old tracked `.sqlite` backup scan:** 9 `.sqlite` files scanned; 0 plaintext passwords and 0 API keys/JWTs/PEM keys found (only bcrypt password hashes in `users`/`parent_registration_requests`). New JSON backup & `secrets.h` are git-ignored.

## Exact next steps

1. Confirm the two stable student IDs in the actual environments without
   inferring from names or local IDs; record any discrepancy.
2. When the owner says `TEST`, run the existing Python, queue, npm, and static
   suites plus both firmware builds, then exercise the enrollment state machine
   against a local Supabase instance and a simulated AS608.
3. After `00600` is approved and applied, insert exactly the two confirmed pilot
   IDs into `fingerprint_pilot_students`.
4. Only after explicit owner approval: back up, apply the six migrations in
   order, deploy `fingerprint-enrollment` (keeping `verify_jwt = true`), then
   provision the device and publish.
