# SMART SCHOOL staged backend deployment plan

## Current local correction status

This plan contains historical release instructions. Production operations remain unapproved for this correction pass. Do not execute the commands below as part of local verification. Before any future release, review the current source and obtain separate approval for each production operation.

The queue recovery procedure is in [Local queue recovery](SMART_SCHOOL_QUEUE_RECOVERY.md). The archive requires free device storage. Preserve existing queue data and do not reset or erase the device to resolve a full queue.

**Preparation only. No production operation has been executed in this run.** Each production migration, Edge deployment, account or registry write, mapping change, website publication, commit, and push still needs explicit owner approval. The physical ESP32 remains fully off-limits.

Each stage still stops when its safety preconditions fail. The approved scope does not include a fingerprint mapping, device activation, attendance test write, firmware upload, erase, reset or enrollment.

**Preparation before stage 1**

1. Resolve the return-after-absence conflict and how staff should see review-required attendance. The current local rule is implemented consistently in SQL, the website, and all firmware feedback paths.
2. Fix the HTTP POST cast, permanent-error queue handling, mapping reassignment safeguards, and explicit two-step quarantine recovery. Preserve existing queued data.
3. The corrected draft uses a device policy of at most 432000 seconds (five days) offline, rejects future scan times, and keeps the five-minute late-review flag. These are still school-policy choices to review before production. Existing NOT_RECORDED rows require Direction correction and are never overwritten.
4. Prepare a protected local credential workflow and supervised fingerprint-slot verification. No student can be identified safely from a slot number or name alone.
5. Prepare a reversible migration with one transaction owner and an explicit recovery script. Inspect the old hosted migration definition and compare it with the local migration before reconciling their filenames/history.
6. After separate TEST authorization, rehearse migration, rollback, permissions, duplicate scans, revoked devices, old timestamps, and website role behavior in a disposable local environment using synthetic identities. Do not seed real student data into it.

Historical verification for an earlier source snapshot recorded 32/32 Python checks, 23/23 Node checks, static Pages/browser/workflow checks, both firmware configurations compiling, and focused queue/Edge/rollback contract checks. Those results predate the final `20261220000100` and `20261220000200` migrations, the latest registration handler edit, and the current rollback cleanup. They do not validate those files. The TEST gate remains in force, and no tests or SQL rehearsals have run against this final set. Current read-only project metadata reports `ACTIVE_HEALTHY` with 15 applied migrations, latest `20261219151209_fingerprint_device_attendance`. No production migration, deployment, account, registry, mapping, website publication, commit, or push has occurred.

**Command convention**

The commands below use the installed Supabase CLI 3.1.0 syntax, inspected through its help output. Run future approved commands from the project directory in PowerShell. PROJECT_REF means the already configured project reference, verified privately before execution. Do not paste a password or secret key into a command, report, or chat.

```powershell
$SupabaseCli = '.\node_modules\.bin\supabase.cmd'
$ProjectRef = 'PROJECT_REF'
```

Credentials should come from the existing approved login or protected environment. Before each write, confirm the exact project and release files. The commands are documentation and were not run.

**Stage 1. Database migration**

Purpose — add the scan timestamp and server transaction, remove direct device access, and keep the school website's required permissions.

Risk — a wrong permission change can interrupt website operations. ALTER/CREATE INDEX and row locks may wait on database traffic. An incorrect migration-history operation can cause old migrations to be replayed.

1. Obtain a current schema and data backup at an approved private location. This prerequisite is unresolved: the older audit names two external SQL files, but they were not found in inspected OneDrive paths, so their hashes cannot be independently rechecked. `supabase/remote-schema-before-migration.sql` is 0 bytes and is not a backup. The historical public JSON snapshot and local SQLite files are not substitutes for a current schema and data backup.
2. Current read-only migration history reports 15 applied migrations, latest `20261219151209_fingerprint_device_attendance`. The historical version-name discrepancy remains documented: hosted version `20261219151209` and local file `20261216000100_fingerprint_device_attendance.sql`; the prior audit reported identical contents. Recheck history and the exact pending list before any write. Do not rename, replay, or mark old migrations applied without evidence.
3. The two prepared pending migrations are `supabase/migrations/20261220000100_device_attendance_edge.sql` (24,687 bytes, SHA256 `5EA0A6B177BF3AA5AB177F9226D4189AC39851625E90A34DAC4BF145C3CFDD18`) and `supabase/migrations/20261220000200_restrict_rls_auto_enable.sql` (366 bytes, SHA256 `98FCB84E6F1764C8B7C62FDDD1568AA67318CFE3AFB8E668309E16B314369B9A`). Both connection-free runner dry runs passed. They made no database connection and do not validate SQL execution. The runner accepts versioned SQL paths inside `supabase/migrations`; it rejects the proposal path.
4. Keep the runner as the single transaction owner. It applies one migration per invocation, records that version transactionally, and requires `SUPABASE_URL`, `DATABASE_URL`, and `SUPABASE_DB_CA_CERT` in the protected local `.env`. Do not print or copy their values.
5. Before any production write, present the exact two files and hashes, verified backup locations, current migration history, recovery script, and project. Stop until the owner explicitly approves applying these exact migrations.
6. After approval only, apply `20261220000100_device_attendance_edge.sql` first and then `20261220000200_restrict_rls_auto_enable.sql`, using the migration runner once per file. Inspect migration history, function permissions, retained website policies, and new definitions through read-only queries. Keep device provisioning, mapping, deployment, and website publication separately gated.

The local connection-free preflight commands are below. Both completed without opening a database connection. They are not SQL execution or rehearsal.

```powershell
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000100_device_attendance_edge.sql --dry-run
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000200_restrict_rls_auto_enable.sql --dry-run
```

These production commands are examples only. Do not run them until the owner explicitly approves both exact migration files and the backup/recovery preconditions are met. The runner applies each file in its own transaction.

```powershell
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000100_device_attendance_edge.sql
node tools/apply-supabase-migration.mjs supabase/migrations/20261220000200_restrict_rls_auto_enable.sql
```

Do not add `--include-seed`, `--include-roles`, or `--include-all`. If the preview includes another migration, stop and resolve it. Do not run the old data-import tools.

**Stage 2. Edge Function deployment**

Purpose — expose the reviewed device-only request handler that authenticates the terminal before using the server transaction.

Risk — deploying the wrong file or project can expose a bad endpoint. The server service key bypasses RLS, so every authorization check matters. A failed deployment can leave the endpoint unavailable.

1. Confirm stage 1 succeeded and the exact function signature exists.
2. Confirm the reviewed dependency version and lockfile. Rehearse bundling only under the separately authorized verification scope.
3. Check the presence of injected `SUPABASE_URL`, `SUPABASE_ANON_KEY`, and `SUPABASE_SERVICE_ROLE_KEY` by name or boolean only. These names are normally supplied by Supabase. Never upload the whole project `.env`, which contains unrelated secrets. Any actual secret change needs separate permission.
4. Keep `[functions.device-attendance] verify_jwt = true` and the handler's Auth `getUser` check.
5. Deploy only `device-attendance` to the verified project.
6. Run the single-function command below, then inspect deployment status. Do not deploy every function or use prune.
7. After TEST permission, exercise unauthenticated and wrong-account rejection using agreed synthetic or device identities. No attendance call is permitted until its write scope is authorized.

```powershell
& $SupabaseCli functions deploy device-attendance "--remote=$ProjectRef" --use-api
```

The command deliberately names one function. No `--no-verify-jwt` or `--prune` is needed. The existing teacher and parent endpoints are separate releases.

**Website release before enabling offline submissions**

Purpose — install the local exact counts and teacher date filter, plus the new review-state workflow once corrected.

Risk — publishing the website affects all school users. A successful backend deployment does not publish the local JavaScript.

The hosted Direction and teacher scripts were previously observed to differ from local source. Website publication still requires explicit owner approval. The current Pages workflow automatically runs tests, builds and deploys when `supabase-migration` is pushed, so any approved push includes those actions. Inspect the final diff and release output. The initial pilot should use the approved website version.

**Stage 3. Device Auth account and registry**

Purpose — give the ESP32 one revocable login tied to TCSF1, without a teacher, parent, or Direction role.

Risk — a stolen device password can impersonate that terminal. A wrong class or profile assignment can give the device the wrong scope. Account creation and registry insertion are separate writes and can fail independently.

1. Obtain permission for one dedicated device Auth account and one registry row with device ID `ESP32-TCSF1-DEV-01` and class `TCSF1`.
2. Generate a unique strong password with an established secure random generator. Save it in the approved private credential location and ignored local `secrets.h`. Do not print it. Do not reuse a school user's account.
3. Use a server-side Supabase Admin `createUser` call with the approved device email, generated password, and `email_confirm: true`. Do not use an invitation flow that sends email. Do not create a `profiles` row or store a school role in editable user metadata.
4. Retain the returned Auth user UUID privately. Inspect whether any profile was created. The metadata inspected during review showed no custom Auth-user trigger, but check again before provisioning.
5. Insert the registry row with both `active=false` and `attendance_enabled=false`. The corrected migration defaults `attendance_enabled` to `true`, so set it explicitly to keep attendance disabled even if the device account is activated later. Its Auth user UUID must be unique and reference the account just created. Use the exact firmware device ID and live class ID.
6. The corrected migration makes `credential_hash` nullable. Leave it NULL for Auth-managed device accounts. Never put the raw Auth password, a reusable device secret, or a fake hash into this legacy field.
7. If Auth creation succeeds but registry insertion fails, leave the account unregistered. The Edge checks deny it. Report the partial result and resume safely. Do not silently delete or recreate accounts.

The future parameterized registry operation would have this shape after the legacy-field choice is approved.

```sql
INSERT INTO public.registered_devices
  (device_id, name, credential_hash, active, class_id, auth_user_id,
   configuration_version, max_offline_seconds, attendance_enabled)
VALUES
  ($1, $2, NULL, false, $3, $4::uuid, gen_random_uuid(), 432000, false);
```

Bind values through the database client. The third value is NULL by design. Do not substitute account details into a saved report. Do not use an upsert that could overwrite an existing terminal.
Bind `$1` to `ESP32-TCSF1-DEV-01`, `$2` to an approved device label, `$3` to the exact live `TCSF1` class ID, and `$4` to the UUID returned for the dedicated Auth account. The device ID is the registry primary key, `auth_user_id` is unique, and the class and Auth IDs are foreign keys. `created_at` uses its database default; `revoked_at` and `last_time_request_at` remain NULL. No fingerprint mapping is part of inactive provisioning.

**Stage 4. Fingerprint-to-student mapping**

Purpose — bind one physical sensor template to one verified active TCSF1 student.

Risk — a wrong association records attendance for the wrong person. Reusing a slot while old events remain queued can misattribute those events.

1. Obtain permission to inspect the selected student's exact live identifier and account relationships for the pilot. Keep their details in the private session, not the report. The student ID is TEXT and must not be invented from a name, local SQLite row, or class position.
2. Confirm the student is active in TCSF1 and that the intended parent and teacher accounts are correctly linked if they are part of the pilot. Do not fix unrelated account links under mapping authorization.
3. Under separate TEST permission, confirm that the selected person matches the intended stored sensor slot. A database mapping does not enroll a fingerprint. If enrollment is needed, obtain separate permission to write one verified empty sensor slot. Never delete existing templates automatically. The current production firmware lacks a supervised enrollment workflow, so that preparation must be resolved first.
4. Confirm there are no pending events using a slot that will be reassigned. Do not reset or clear the queue to make this check pass.
5. Obtain permission for one mapping using the approved device ID, template ID, and exact live student ID. Insert it inactive, preserving its creation time and allowing duplicate keys to fail visibly.
6. Read back the association privately. The unique `(device_id, template_id)` key prevents multiple rows for a slot. The active-student unique index also limits active mappings for the same student/device.
7. Keep both registry and mapping inactive until the one-student pilot is authorized.

The future parameterized mapping insert would be as follows.

```sql
INSERT INTO public.fingerprint_template_mappings
  (device_id, template_id, student_id, active)
VALUES
  ($1, $2::smallint, $3, false);
```

Do not assume that template 1 or 2 belongs to any named student. Slot verification supplies that evidence.

**Stage 5. First test with one TCSF1 student**

Purpose — prove one real scan reaches the correct lesson and appears to the right school users, with no duplicate attendance.

Risk — a successful pilot writes a real attendance record, scan receipt, audit record, and possibly a lesson occurrence. It may be visible to the parent and teacher immediately. A firmware upload changes the physical device.

1. Obtain explicit TEST permission for this one-student pilot. Separately obtain permission for its production writes, device/mapping activation, and firmware upload. Record which exact student, date, lesson, and device are covered privately.
2. Prepare the configured build with the correct project, publishable key, verified TLS CA, dedicated credentials, and `SMART_DEVICE_CONFIGURED=1`. Confirm the reviewed firmware source and protect the credential-bearing build files. A compile alone does not prove the device has credentials or that the network path works.
3. Upload only after the separate firmware-upload authorization. Verify the correct connected board/port under the approved hardware test scope. Preserve NVS and sensor templates. Do not erase flash or use mock mode to write production attendance.
4. Read the live timetable and choose a real scheduled TCSF1 lesson currently in progress. Use a student with no existing attendance for that occurrence and no unresolved return hold for the first basic pilot. Confirm any previous-session condition. Do not change the timetable or clock to force acceptance.
5. Activate exactly the reviewed registry row and mapping in one approved transaction. Require the expected Auth UUID, class, student, and template values in the update conditions. Assert exactly one row of each was changed, otherwise roll back. Activation must leave unrelated devices and mappings untouched.
6. Confirm authenticated server time synchronization and a healthy queue. A time request should not write attendance.
7. Have the one approved student scan once. Expect CONFIRMED only after a durable server receipt. Inspect exactly one PRESENT row for the correct student/lesson/date, one completed scan receipt, and an audit entry. The occurrence may already exist or be newly created.
8. Inspect Direction attendance, the assigned teacher's roster/history, and the correctly linked parent's view. Confirm the same student and school date and the agreed review/entry state. Do not create a parent account merely to finish the pilot unless separately authorized.
9. Within the approved pilot scope, repeat the finger scan once. Expect ALREADY_RECORDED and no second attendance row. This creates another scan-event receipt. A same-event network retry should return its original receipt and create no extra event.
10. Record the result without passwords, tokens, names, or account IDs in the shared report. Deactivate the pilot device and mapping after the authorized pilot window if that was included in the permission. Otherwise request that specific production change before doing it.

Offline power-loss, invalid mappings, revoked accounts, forged fields, and role-isolation cases belong in the synthetic preflight suite. Broader physical or production trials require their own TEST scope. No one should claim end-to-end success until the agreed checks have actually run.

**Recovery sequence after a failed stage**

Before migration COMMIT, an error should roll back the whole migration. This requires the single-transaction arrangement above. A successful COMMIT requires a new authorized recovery transaction.

For a device problem after deployment, the preferred first response is to disable that device and stop new device submissions while preserving school history. Obtain permission for the exact recovery action unless the user already authorized it as part of the deployment window.

1. Set the affected device inactive and record its revocation time. This blocks new Edge requests after in-flight work finishes. If the whole new service must stop, revoke service_role EXECUTE on the new function as an additional authorized change.
2. Preserve queued firmware events, scan receipts, new attendance, and audit entries. Do not delete and replay them automatically.
3. Restore only the website permissions or previous website release that the fault requires. Keep the old device direct-write path disabled unless explicitly reviewed and approved. Restoring every prior grant would also restore the unsafe mapping-table TRUNCATE permission.
4. Leave the added timestamp column and index in place during incident recovery. Removing the column would discard timestamps for stored scans and usually provides no immediate benefit.
5. If full structural reversal is necessary, first stop devices, capture the current state, enumerate affected rows/dependencies, and review a dedicated reversal migration. Restore exact approved definitions and reconcile migration history. Do not rerun all old migrations or restore a whole database over legitimate newer school records.
6. Any correction or deletion of pilot attendance, any account deletion, any credential change, and any sensor/flash erasure is a separate authorization. Use the established school correction process where appropriate, keeping the original evidence.

The local rollback draft at `supabase/proposals/device_attendance_edge.rollback.sql` was updated after the earlier rehearsal to remove four `device_configuration_gate` triggers and `serialize_device_configuration_changes()`. The prior rehearsal covered an older rollback draft. The updated file has not been replayed; any new rehearsal remains behind the literal TEST gate. Static review shows no attendance or receipt deletes, and the rollback does not restore the unsafe legacy direct-write policies.

**Permissions required from the user**

| Permission | Exact scope |
| --- | --- |
| Local implementation approval after this review-only task | Correct the listed SQL, handler, firmware, and website gaps without production changes. |
| TEST for synthetic verification | Run the named disposable database, Edge, permissions, and website checks with synthetic data. |
| Database production approval | Apply the exact final migration to the verified project, including only its reviewed schema/permission/history changes. |
| Function deployment approval | Deploy only the reviewed `device-attendance` function. |
| Secret change approval, if needed | Set or rotate only explicitly named credentials. No project-wide key rotation is implied. |
| Device provisioning approval | Create one dedicated Auth account and its inactive registry row, with the reviewed legacy-field treatment. |
| Mapping approval | Inspect the chosen real identity privately and add the one approved inactive mapping. |
| Sensor enrollment approval, if needed | Write one verified empty fingerprint slot, without deleting other templates. |
| Website release approval | Publish the reviewed pages, including the GitHub push and its test/deploy workflow. |
| Firmware-upload approval | Upload the exact reviewed configured build to the identified ESP32 without erasing flash. |
| Production pilot approval plus TEST | Activate the one device/mapping and permit the named student's real attendance/scan/audit writes and agreed duplicate check. |
| Recovery approval | Apply the exact rollback, deactivation, correction, deletion, or credential action, unless already explicitly included in the rollout permission. |

No production permission is being inferred from approval of this report.


**Local correction notes for the rollout**

- The inactive registry row must use `credential_hash = NULL`; Auth is the only device credential.
- The device time response supplies `configuration_version`. The ESP32 must receive that response before it can queue a scan. A mapping, timetable, or active roster change rotates the version and old queued events are quarantined.
- A prior absence or active hold returns `REVIEW_REQUIRED` and creates no new PRESENT row. Direction must authorize the exact future lesson and date; the next scan consumes that approval and records the attendance authorization.
- A `NOT_RECORDED` row remains unchanged until Direction uses the append-only correction workflow.
- Static review of the rollback draft shows it stops the route and retains receipts. The updated trigger cleanup has not been rehearsed. It does not restore the old unsafe direct-write grants.
