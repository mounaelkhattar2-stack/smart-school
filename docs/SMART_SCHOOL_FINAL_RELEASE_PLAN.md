# SMART SCHOOL controlled release plan

## Disposition

Preparation is complete for review, but production release is not ready. No
production migration, deployment, provisioning, push, or publication was performed
in this pass. Explicit owner approval is still required for each production
change. A current schema and data backup has not been verified, so migration
application remains blocked until that recovery prerequisite is resolved.

Evidence lives in [the readiness audit](SMART_SCHOOL_RELEASE_READINESS_AUDIT.md)
and [the security review](SMART_SCHOOL_SECURITY_REVIEW.md).

## Current evidence

- The hosted project is `ACTIVE_HEALTHY`. Its migration history has 15 rows and
  still ends at `20261219151209_fingerprint_device_attendance`. The two new
  migrations below are not recorded as applied.
- `20261220000100_device_attendance_edge.sql` is 24,687 bytes with SHA256
  `5EA0A6B177BF3AA5AB177F9226D4189AC39851625E90A34DAC4BF145C3CFDD18`. Its
  proposal copy is byte-identical.
- `20261220000200_restrict_rls_auto_enable.sql` is 366 bytes with SHA256
  `98FCB84E6F1764C8B7C62FDDD1568AA67318CFE3AFB8E668309E16B314369B9A`.
- The connection-free runner dry run was reported successful for both files.
  This did not execute the SQL or verify it against PostgreSQL. The runner reads
  `SUPABASE_URL`, `DATABASE_URL`, and `SUPABASE_DB_CA_CERT` from `.env`, and only
  accepts a versioned SQL file under `supabase/migrations`. No runner source
  change was needed.
- The rollback draft now drops all four configuration gate triggers before
  dropping their shared function. It disables only the explicitly selected
  device and contains no attendance or receipt deletion. It has not been run
  against PostgreSQL.
- The workspace schema dump is empty. The separately documented schema and
  school-data dump files were not found in the searched workspace locations, so
  their recorded abbreviated hashes cannot be verified. Older local backups
  exist, but they do not establish a current complete schema and data backup.
- Three hosted Edge Functions are active. `device-attendance` is not deployed.
  The local `parent-register-request` source is modified. The other two local
  direction functions are not modified in the current worktree.
- The website build and firmware builds were reported successful in prior
  preparation. They were not rerun in this pass. Tests and simulations remain
  behind the literal `TEST` gate.

## Release sequence

Each numbered action requires explicit owner approval before it runs.

### 1. Apply the reviewed migrations (production)

Use the versioned files under `supabase/migrations`. The proposal path is
rejected by the runner. Apply the enrollment chain in this exact order, because
each file depends on the previous one:

1. `20261220000100_device_attendance_edge.sql` — device attendance schema, RPC,
   and the grant revocation that removes authenticated table reads.
2. `20261220000200_restrict_rls_auto_enable.sql` — guard for the platform
   `rls_auto_enable()` ACL.
3. `20261220000300_fingerprint_enrollment.sql` — enrollment requests, five
   service RPCs, and the `enrollment_request_id` mapping column.
4. `20261220000400_fingerprint_enrollment_recovery.sql` — review table plus
   `service_get_latest_fingerprint_enrollment`, the only durable read path for
   the Direction dashboard.
5. `20261220000500_fingerprint_enrollment_review.sql` — replaces the four
   enrollment write RPCs so a conflict or uncertain outcome opens a review,
   blocks the terminal, and can be resolved once by Direction.
6. `20261220000600_fingerprint_pilot_allowlist.sql` — server-side two-student
   pilot allowlist, the per-student template cap derived from it, the
   `SLOT_MAPPING_MISMATCH` failure code, and the sensor/server slot
   reconciliation. This migration creates `fingerprint_pilot_students` **empty**
   on purpose; until an operator inserts the two confirmed stable student IDs
   every enrollment is refused.

The connection-free previews are:

```powershell
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000100_device_attendance_edge.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000200_restrict_rls_auto_enable.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000300_fingerprint_enrollment.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000400_fingerprint_enrollment_recovery.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000500_fingerprint_enrollment_review.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000600_fingerprint_pilot_allowlist.sql --dry-run
```

The production commands are below and require explicit owner authorization. Do
not substitute `supabase db push`.

```powershell
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000100_device_attendance_edge.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000200_restrict_rls_auto_enable.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000300_fingerprint_enrollment.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000400_fingerprint_enrollment_recovery.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000500_fingerprint_enrollment_review.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000600_fingerprint_pilot_allowlist.sql
```

After `00600`, an operator must insert exactly the two confirmed pilot students
into `fingerprint_pilot_students` before any enrollment can succeed. Do not
insert a row from a display name or a local SQLite ID; use the stable IDs
verified against live Supabase. While the table is empty the correct behaviour
is that every `start` returns `STUDENT_NOT_ALLOWED`.

Before any command, obtain and verify a current recovery backup. No isolated
database rehearsal or rollback rehearsal is established by current evidence.
After all six commands, confirm every migration-history row, the service RPCs
and grants, all four configuration gate triggers, the new columns and tables,
and the `rls_auto_enable()` ACL state with the read-only queries in the release
manifest. Also confirm that `authenticated` still has no direct read on
`fingerprint_enrollment_requests`, `fingerprint_enrollment_reviews`, or
`fingerprint_pilot_students`, that `fingerprint_pilot_students` contains exactly
the two confirmed pilot rows, and that `service_get_latest_fingerprint_enrollment`
is executable by `service_role` only.

### 2. Deploy approved Edge Function source

The hosted project currently has active versions of
`direction-account-management`, `direction-parent-registration`, and
`parent-register-request`. `device-attendance` and `fingerprint-enrollment` are
absent. Deploy `device-attendance` only after migration 00100, and
`fingerprint-enrollment` only after migrations 00300 through 00600. The
modified local `parent-register-request` source is a separate deployment and
also needs explicit approval. Do not redeploy the unchanged direction functions
without a reviewed source change.

`fingerprint-enrollment` must keep `verify_jwt = true`; its device actions rely
on the device Auth user and its Direction actions require an `ACTIVE` `DIRECTION`
profile checked inside the function. The dashboard calls `latest` and `resolve`,
which only exist in the current source.

The four local functions read `SUPABASE_URL`, `SUPABASE_ANON_KEY`, and/or
`SUPABASE_SERVICE_ROLE_KEY`. Do not print their values. Three functions import
the Supabase JS SDK from `esm.sh` using the broad major-version selector `@2`;
only `device-attendance` pins the SDK to `2.119.0`. Dependency bundling has not
been verified in this pass.

### 3. Prepare one inactive device

Create one dedicated Auth user only after explicit approval. Keep it out of
`profiles`. Insert one registry row using the verified live TCSF1 class ID and
new Auth user UUID. Set `active=false` and `attendance_enabled=false` explicitly,
use `credential_hash=NULL`, and set `max_offline_seconds=432000`. The migration
defaults `attendance_enabled` to true, so the explicit false value is required.
Do not create fingerprint mappings or activate the account during this step.

The device remains inactive until student identity, mapping, TLS and firmware
readiness are reviewed and separately authorized.

### 4. Publish the website

The Pages workflow runs on every push to `supabase-migration` and can also be
started manually. A push runs `npm run check`, workflow validation, the Pages
build, and static route checks before deploying. The push therefore needs both
the literal `TEST` authorization and explicit approval to publish. Confirm the
repository variables `SUPABASE_URL` and `SUPABASE_PUBLISHABLE_KEY` are set
without exposing their values.

### 5. Push a reviewed file list

Two commits are ahead of `origin/supabase-migration`, and the working tree has
additional edits and untracked files. No files are staged. Do not use
`git add -A`. Use the explicit manifest only after review. The remote repository baseline
already tracks `data/session-secret`, SQLite files, and historical database
backups. `.gitignore` does not untrack those existing paths. Treat that baseline
as a separate security issue and do not describe the repository as free of
database or secret material.

## Recovery

Run `supabase/proposals/device_attendance_edge.rollback.sql` only after explicit
rollback authorization, with `app.smart_school_rollback_device_id` set to the one
approved device. The draft disables that row, removes the service RPCs, version
triggers, and four configuration gate triggers, and preserves attendance and
receipt rows. It has not been rehearsed against a database.

## Release file inventory

The earlier candidate scope was too broad to use for staging. Review
`SMART_SCHOOL_RELEASE_FILE_MANIFEST.md` for the exact paths already present in
the two local commits and the paths still modified or untracked. Nothing in that
inventory is staged or approved for push. Review database and sidecar files,
backup artifacts, diagnostics, and secret-bearing paths individually before
preparing any push.

No ESP32 upload, reset, erase or activation is authorized.
