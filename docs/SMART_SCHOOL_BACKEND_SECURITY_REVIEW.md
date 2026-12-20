# SMART SCHOOL backend security and compatibility review

**The local correction pass is complete, but production approval is still blocked until TEST and deliberate production permissions are granted.** The main tables and request formats match. However, return restrictions, offline recovery, provisioning, and deployment recovery still have gaps. This document records the review and the local corrections. It does not authorize or perform production changes.

The review used live database metadata captured on December 19, 2026 at 23:04 UTC, the local source, the public website JavaScript, and official documentation. The database session used a repeatable-read, read-only transaction and ended with ROLLBACK. No student, parent, teacher, Auth account, or attendance rows were read for this review. Earlier aggregate counts are historical evidence only.

No SQL proposal was applied. No function was deployed. No account or mapping was created. No firmware was uploaded. No tests or simulations ran. Local files created for this review contain documentation, public source snapshots, and database definitions and permissions.

**Corrections to the earlier handoff**

- `SMART_CLASS_TCSF1/backend_manager.cpp:84` still uses a writable cast in the HTTP POST call. The earlier edit command assigned the replacement to a variable but wrote the original content. My claim that the safe String overload was already in place was incorrect. The earlier successful builds therefore do not establish that change. The local source has since been corrected. The changes remain untested because TEST was not authorized.
- The live `students.student_id` type is TEXT. It must be copied exactly from the verified live student record. Earlier instructions that called it a student UUID were incorrect. Auth user IDs and event IDs do use UUIDs.
- The 7-day offline window, 2-minute future tolerance, 5-minute review threshold, 120-event-per-minute limit, and 32-event local queue were implementation choices in the draft. They have not been approved as school rules.

**Findings that need resolution**

| Priority | Finding | Practical effect | Needed before approval |
| --- | --- | --- | --- |
| High | Return restrictions conflict with the website | SQL lines 152–159 record PRESENT even with an active entry hold. It does not use a Direction approval, close the hold, or add an attendance authorization. The existing teacher RPC follows a different process. | Agree on one attendance/entry rule and implement the complete workflow. |
| High | A device record can prevent the existing return approval | The live `direction_decide_return` rejects approval when attendance already exists for that student and lesson. A device PRESENT row can therefore block approval for the same lesson while leaving the hold active. | Resolve this conflict before a student with a hold can use the device. |
| High | Review flags are not acted on consistently | The SQL returns `access_review`, but the website does not display `access_status`. Background firmware sync ignores the review flag and previous absence. A fresh duplicate also exits SQL before computing those flags. | Preserve and display the review state on immediate replies, retries, duplicates, and website views. |
| High | Device registration instructions omit a required field | The live `registered_devices.credential_hash` is NOT NULL with no default. The new path authenticates through Supabase Auth and never uses that field. | Decide and document a compatible treatment for the unused legacy field. Do not store the device password there. |
| High | Mapping changes can reinterpret queued events | The queue stores a template number and time, but no mapping version. Updating a mapping's student while keeping its original creation time could attribute an older queued scan to the new student. The mapping lookup is also not locked against a simultaneous edit. | Prevent reassignment while events are pending, preserve mapping history or version, and define in-flight revocation behavior. |
| High | Deployment and recovery are incomplete | The proposal is outside the migration folder. Local and hosted versions of the old migration differ. There is no tested down migration. The existing migration runner wraps a transaction around a proposal that already contains BEGIN/COMMIT. | Reconcile history, choose one transaction owner, prepare a recovery script, and rehearse after TEST permission. |
| Medium | A permanent error can block every later queued scan | An event ID conflict returns no durable acknowledgement. The firmware keeps retrying the first event. HTTP 400 or persistent 403 also leaves that event at the front. | Add an operator-visible recovery path that preserves the event and does not silently delete it. |
| Medium | Offline timestamps rely on a trusted terminal | Authentication proves which device account sent the request. It cannot prove a physical fingerprint scan or independently verify the supplied scan time. A compromised registered terminal can report any of its mapped template IDs within the allowed time window. | Explicitly accept that trust model and approve the offline time rules. |
| Medium | The previous-session lookup is incomplete | It selects the latest existing occurrence. If a scheduled lesson has no occurrence row, the code can fall back to an older lesson and give a misleading previous absence result. | Define the immediately preceding scheduled session and represent missing attendance as UNKNOWN. |
| Medium | Hosted website has older attendance code | Hosted Direction counting lacks the local exact counts. Hosted teacher Realtime handling lacks the school-date filter. An old queued scan can alter today's displayed roster when the weekly lesson ID matches. | Release the reviewed website changes before offline attendance is enabled. |
| Medium | Limited operational diagnosis and rate limiting | Most SQL failures become a generic 503 with no internal diagnostic record. The 120-per-minute limit only counts stored new events. Time requests, retries, invalid requests, and failures before storage are outside that limit. | Add safe error categories/correlation IDs and a request-level rate policy. Never log passwords, JWTs, or student details. |

**Step 1. Every SQL operation**

The proposal creates no new table. It adds one column and one index, creates one database function, drops 11 device policies, and changes permissions. It leaves row-level security enabled on the existing tables. All relevant tables inspected in the hosted database currently have RLS enabled.

| SQL lines | Operation | Objects affected | Effect and risk |
| --- | --- | --- | --- |
| 5 | BEGIN | Current database transaction | Groups the proposal's changes when run as a standalone transaction. It must not be nested in the existing migration runner unchanged. |
| 7 | Add nullable `scanned_at timestamptz` | `device_scan_events` | Old rows would have NULL in the new field. Existing values are not overwritten. The ALTER needs a table lock. |
| 8–9 | Create `device_scan_events_received_idx` | `device_scan_events` | Speeds the per-device rate count. Index creation uses database resources and can block writers. IF NOT EXISTS does not verify an existing index has the expected definition. |
| 13 | Revoke EXECUTE | `device_submit_fingerprint_attendance(text,smallint,uuid)` | Stops public, anonymous, and logged-in clients from using the old RPC. Its definition remains. Old firmware using it would stop submitting. |
| 14 | Drop `device_registry_self_read` | `registered_devices` | Removes direct device registry reads. |
| 15 | Drop `fingerprint_mapping_self_read` | `fingerprint_template_mappings` | Removes direct mapping reads. |
| 16 | Drop `students_device_mapping_read` | `students` | Removes the device-specific student read rule. Existing school-role read rules remain. |
| 17 | Drop `lessons_device_class_read` | `lessons` | Removes the device-specific timetable read rule. |
| 18–19 | Drop `occurrences_device_class_read` and `occurrences_device_class_insert` | `lesson_occurrences` | Removes direct device occurrence access and creation. |
| 20–21 | Drop `attendance_device_mapping_read` and `attendance_device_mapping_insert` | `attendance` | Removes direct device attendance reads and writes. School-role reads remain. |
| 22 | Drop `device_scan_events_self_access` | `device_scan_events` | Stops devices editing their own stored receipts directly. |
| 23 | Drop `entry_holds_device_mapping_read` | `entry_holds` | Removes device-specific hold reads. |
| 24 | Drop `corrections_device_mapping_read` | `attendance_corrections` | Removes device-specific correction reads. |
| 25 | Revoke ALL from PUBLIC, anon, authenticated | Registry, mapping, and scan-event tables | Removes table-level client privileges. This also closes the live authenticated TRUNCATE, TRIGGER, and REFERENCES grants on the mapping table. |
| 26 | Revoke named column SELECT grants | `registered_devices` | Necessary because the old migration gave column-level access separately. |
| 27 | Revoke authenticated INSERT | `attendance`, `lesson_occurrences` | Applies to every signed-in client, including website users. Inspected teacher code writes through SECURITY DEFINER RPCs owned by postgres, so that route should remain available. |
| 29–31 | Grant service SELECT | Registry, mappings, profiles, students, lessons, occurrences, attendance, corrections, holds | Lets server code look up identity, timetable, and history. These are permissions, not row edits. |
| 32 | Grant service UPDATE | `registered_devices` | Enables the registry row lock. The new function does not update registry values. |
| 33 | Grant service SELECT, INSERT, UPDATE | `device_scan_events` | Lets the function create and finish receipts. |
| 34 | Grant service INSERT | `lesson_occurrences`, `attendance`, `audit_log` | Enables new attendance transactions and audit records. |
| 36–180 | Create or replace service RPC | `service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz)` | Adds the implementation described below. The live metadata confirms this function does not yet exist. |
| 181–182 | Restrict new RPC execution | New service RPC | Removes PUBLIC/anon/authenticated execution and grants service_role. Database administrators still retain administrative authority. |
| 183 | COMMIT | Current transaction | Makes the changes durable. Later ROLLBACK cannot reverse them. |

The grant statements add permissions to `service_role`. They do not narrow its existing permissions. The live role already has broad writes on these tables and bypasses RLS. The new RPC being SECURITY INVOKER means it runs with the calling service role's privileges. It does not regain a device-level RLS boundary.

The draft grants UPDATE explicitly only on the registry, but also uses locking reads on students, lessons, and occurrences. Those reads need UPDATE permission too. Live metadata confirms the service role currently has it. A fresh environment with only the explicit grants in this file could fail. The dependency should be documented or made explicit before deployment.

**What the new function does when a scan arrives**

| SQL lines | Action | Review |
| --- | --- | --- |
| 64–68 | Validate identifiers and finite timestamp | Rejects missing and out-of-range values. Uses parameters and fixed SQL, with no dynamic SQL built from request values. |
| 70–75 | Find and lock the active device, reject school profiles | Matches the Auth user and device ID. Serializes requests for the same device. A registry deactivation waits for an in-progress transaction to finish. |
| 76–84 | Look up the existing device/event pair | Replays the stored receipt for an identical retry. Changed template/time is rejected. Old receipts from the former RPC may not contain the new acknowledgement fields. |
| 86–92 | Rate count and insert PROCESSING event | New events over 120 per minute are delayed. The PROCESSING row is part of the same transaction, so a transaction failure does not leave a partial receipt. |
| 96–107 | Validate time, mapping, and student | Requires a current active mapping and an active student in the registered class. Also rejects scans too far before registration. Mapping identity/history concerns remain as listed above. |
| 108–122 | Convert UTC to Casablanca and choose one lesson | Uses the school timezone and a start-inclusive/end-exclusive interval. Zero or multiple matching lessons are rejected. It uses today's timetable definitions for old scans and does not handle holidays or cancelled dates separately. |
| 123–132 | Create or reuse an occurrence and lock it | Reuses the unique lesson/date key and checks its stored start/end. An occurrence can be created even when a later check rejects attendance. |
| 133–140 | Inspect existing attendance and latest correction | Existing effective PRESENT returns ALREADY_RECORDED. Existing ABSENT or NOT_RECORDED returns a review rejection. Existing attendance is never overwritten. This means a pre-created NOT_RECORDED row blocks a new PRESENT scan. |
| 142–153 | Find previous occurrence and calculate review flag | Checks previous effective absence, upload delay, and active holds. Does not implement the existing Direction approval workflow. |
| 154–167 | Insert PRESENT using the unique attendance key | Prevents duplicate rows. A simultaneous insert by another producer can produce a review rejection rather than ALREADY_RECORDED. No overwrite occurs. |
| 168–170 | Add an audit entry | Records successful new attendance. `actor_user_id` is NULL because it references school profiles and device users have no profile. Device attribution remains in the scan-event table. |
| 172–178 | Store the final receipt and return it | Durably records successful and rejected events. `durably_recorded=true` means the event outcome is stored. A REJECTED receipt does not mean attendance was saved. |

**Existing data**

Applying this proposal alone does not update or delete existing student, parent, teacher, or attendance rows. It changes schema, rules, and permissions. The new nullable scan column changes the table definition, with NULL for existing events.

Later calls to the new function may insert a lesson occurrence, attendance row, scan event, and audit entry. They update their own scan event to store the outcome. They read students, profiles, mappings, lessons, previous attendance, corrections, and holds. They do not update student identities, parent links, teacher records, old attendance, holds, or return decisions. No new attendance trigger was found in the live metadata inspected.

**Are the access rules secure?**

The proposal improves the device boundary by removing direct access to attendance and stored scan receipts. It also removes an existing authenticated mapping-table TRUNCATE grant. RLS does not protect table-wide TRUNCATE operations. This finding concerns the SQL grant itself. No destructive call or REST route exploit was attempted.

The device still has a normal authenticated account. The existing `subjects_read` policy allows all authenticated users to read subjects. Some general authenticated RPCs can also be attempted, with their own role checks. It would therefore be inaccurate to say a device can access literally only the two new actions. A complete project-wide device isolation claim would need an additional audit of every public function, view, storage policy, and general authenticated grant.

The Edge endpoint limits the device to time lookup and attendance submission for its registry identity. The service role has much broader power and bypasses RLS. Its secrecy and the handler's explicit checks are critical. The browser and firmware must never receive that server key.

**Rollback and website impact**

There is no completed rollback script in the proposal. BEGIN/COMMIT provides transaction failure protection only while that transaction is open. A post-deployment recovery needs a separate script based on the captured previous grants, policies, and function definitions.

The existing `tools/apply-supabase-migration.mjs` starts a transaction, executes the supplied file, then records migration history and commits. If supplied this proposal unchanged, its inner COMMIT would end the surrounding transaction before the history insert. Do not use that combination.

Existing website attendance reads use the retained school-role policies. The live teacher RPCs are SECURITY DEFINER owned by postgres. Direction corrections and return decisions also use guarded privileged functions. Those paths should survive the proposed grant changes, based on source and metadata inspection. Runtime proof is pending TEST permission.

The return workflow can still break functionally even if all SQL permissions work. A device can insert PRESENT while an active hold remains, and the existing approval function then rejects approval for the already recorded lesson. This is a release blocker.

**Step 2. Edge Function review**

| Area | What is present | Limitation or missing work |
| --- | --- | --- |
| Device authentication | Requires a Bearer header, calls Auth `getUser`, checks active registry ownership and absence of a profile. SQL repeats device authorization. Config keeps `verify_jwt=true`. | Platform JWT checks alone are insufficient for authorization. Keep the handler check. Runtime compatibility with this project's Auth configuration remains untested. |
| Student identity | Client cannot supply student, class, teacher, or attendance status. SQL gets student data from the mapping and live roster. | This proves database association. Physical finger ownership depends on supervised enrollment and the correct sensor slot. |
| Fingerprint mapping | Validates template 1–127. SQL requires the device/template pair, active mapping, no revocation, matching active class/student. | No mapping version in the queued event and no supervised production enrollment flow in the firmware. |
| Duplicate protection | UUIDv4 request event, per-device receipt, device row lock, and unique occurrence/student key. | An event-ID conflict can block the local queue. Old-format receipts need an explicit compatibility decision. |
| Time | Requires UTC with seconds and Z, validates the date format, converts in SQL to Africa/Casablanca. | Permits up to seven days old and two minutes ahead. Current mapping/timetable may differ from the scan time. Two-minute tolerance can cross a lesson boundary. |
| Errors | Generic 400/401/403/405/415/429/503 responses. Sensitive database messages are not returned. | SQL permission errors and unauthorized devices both appear as 403. There are no safe internal diagnostic IDs, no explicit outbound timeout, and no permanent-error queue recovery. |
| Permissions | Only the service role may call the proposed RPC. Dedicated caller and admin clients are separate. | Admin bypasses RLS and is shared project-wide. The new grants do not make it a narrow device service role. |
| Secrets | Reads injected environment variables. No literal server secret appears in this function. `secrets.h` and `.env` are ignored by Git. | Ignoring files does not protect compiled firmware binaries that embed device credentials. Keep credential-bearing build output private. Dependency lockfile is missing for this Edge Function. |
| Unauthorized requests | POST only, JSON content type, 1 KiB body limit, field allow-list, explicit ID checks, Auth verification, device/class/mapping checks. | `String(action)` accepts coercible values although later checks require a literal string. Make action validation strict. Rate control currently covers stored new events only. |

The official documentation currently supports the firmware's use of a session JWT in Authorization and a publishable key in apikey. It also confirms that the platform may accept API keys for compatibility, making the explicit `getUser` and device checks essential. Do not disable JWT verification as a troubleshooting shortcut.

CORS/OPTIONS handling is absent. That is compatible with the current ESP32 caller because it is not a browser request. The website reads attendance through Supabase rather than calling this function. A future browser-based device tool would need a deliberate CORS design.

**Step 3. Compatibility**

The live metadata contains every existing table and column referenced by the new SQL function, including correction timestamps and active holds. The deliberate additions are the scanned timestamp column, the event-rate index, and the service RPC. The unique keys for lesson/date and occurrence/student exist. Mapping primary and active-student unique indexes also exist. No public attendance status constraint prevents PRESENT or the proposed text access status.

| Contract | ESP32 sends or accepts | Edge/SQL expects or returns | Result |
| --- | --- | --- | --- |
| URL | `/functions/v1/device-attendance` | Same function name | Matches |
| Device | `ESP32-TCSF1-DEV-01` | Device ID string matching the registry | Matches the format, registration still needed |
| Time request | `action`, `device_id` | Same fields | Matches |
| Attendance request | `action`, `device_id`, `template_id`, `event_id`, `scanned_at` | Same fields | Matches |
| Template | Integer 1–127 | Integer 1–127 / SQL smallint | Matches |
| Event | UUIDv4 string | UUIDv4 string / SQL UUID | Matches |
| Scan time | UTC `YYYY-MM-DDTHH:mm:ssZ` | Same format / timestamptz | Matches |
| Stored outcome | Matching `event_id`, true `durably_recorded`, recognized `result` | Same acknowledgement fields | Matches new receipts |
| Attendance result | CONFIRMED, ALREADY_RECORDED, REJECTED | Same result values | Matches |
| Previous state and review | Parses `previous_status` and `access_review` | Same field names | Parsed, but some display paths ignore review |
| Temporary failure | Retains event and backs off | 429 or 503 | Matches retry behavior |
| Permanent rejection | Removes event only with a durable receipt | Business rejections are HTTP 200 with receipt | Matches, but operator visibility of the specific reason is weak |

Ordinary PRESENT rows contain the student, class, teacher, date, lesson, and subject fields used by all three website roles. Attendance is already in the Realtime publication. RLS still limits parents to their child and teachers to their permitted classes. The teacher page's subscription additionally filters by teacher ID.

The local Direction, teacher, and parent code can display basic PRESENT status. The review flag and exact scan time are not displayed. The exact scan time lives in `device_scan_events`, which the website cannot read after the proposed revoke. If staff need it, add a restricted staff-facing read route.

The downloaded hosted `app.js`, `direction-data.js`, and `enseignant.js` differ from the local source. Hosted `parent.js` matches. The hosted Direction count can use a truncated attendance response, and its pagination lacks stable ordering. The hosted teacher callback lacks the local date filter. Both local and hosted views omit the new access-review state.

Other existing limits remain. Parent history has no pagination, teacher history stops at 500 rows, several Direction joins use one response page, and teacher/parent views primarily display original status rather than the latest correction. Direction's exact counts also count original statuses. These are not new schema mismatches, but they limit a claim that the whole history is always correct.

No account-specific browser session, end-to-end write, device request, compiled code, or runtime suite was exercised during this review. The selected student's live ID, parent relationship, physical fingerprint slot, current lesson, and existing attendance still need verification before the one-student pilot.

**Evidence and source locations**

- SQL proposal at `supabase/proposals/device_attendance_edge.sql`.
- Handler at `supabase/functions/device-attendance/index.ts`.
- Caller and receipt handling at `SMART_CLASS_TCSF1/backend_manager.cpp`, especially lines 76–84 and 156–208.
- Background feedback at `SMART_CLASS_TCSF1/SMART_CLASS_TCSF1.ino`, lines 178–187.
- Live definitions, permissions, constraints, and publication membership at `build/backend-security-metadata.json`.
- Read-only collection script at `build/inspect-backend-security.mjs`.
- Public website snapshots at `build/hosted-review-app.js`, `build/hosted-review-direction-data.js`, `build/hosted-review-enseignant.js`, and `build/hosted-review-parent.js`.
- Installed Supabase CLI 3.1.0 help was read for migration creation, migration listing, database dump/push, and function deployment. No deployment command was executed.
- Official docs were retrieved and cached in `build/edge-auth.txt`, `build/edge-auth-headers.txt`, `build/edge-secrets.txt`, `build/postgres-select.txt`, and `build/postgres-row-security.txt`. The web search tool returned no usable results, so these direct official-page downloads supplied the reference material.

The deployment order and permission gates are in `docs/SMART_SCHOOL_BACKEND_DEPLOYMENT_PLAN.md`.


## Local correction status

The following local corrections now exist. The authorized TEST phase checked their source contracts and synthetic behavior; full PostgreSQL and Deno runtime execution remains pending because no disposable emulator/runtime is installed:

- The Edge handler accepts only strict time or attendance actions, adds a request ID, calls a database-backed clock endpoint, and requires a device configuration UUID for attendance.
- The SQL draft has one transaction owner. The local migration runner rejects top-level BEGIN, COMMIT, and ROLLBACK inside a migration, so migration history and schema changes commit together.
- registered_devices.configuration_version rotates when a fingerprint mapping changes. Queued events carry that UUID and are rejected for review if the device configuration has changed.
- The legacy credential_hash column becomes nullable. The new Auth account path does not copy or store a device password hash there.
- A scan during an active return hold or after an unresolved prior absence returns a durable REVIEW_REQUIRED receipt. It does not insert PRESENT. After Direction authorization, a later scan records one attendance authorization, closes the hold, and writes a return event.
- Existing NOT_RECORDED rows are never overwritten by a device. They are shown to Direction as a review item and can be corrected through the existing append-only correction function.
- The ESP32 uses HTTPClient::POST(String(body)), persists the configuration UUID, quarantines permanent queue errors, and shows review warnings in immediate and background paths. Old queue bytes are preserved under legacy_state during format migration.
- Direction, teacher, and parent local pages show effective status, access review, and NOT_RECORDED explicitly. The local source still requires a separately authorized website release before hosted pages change.

These edits are source preparation only. They do not prove compilation, SQL execution, Edge deployment, browser behavior, or hardware behavior.


### Resolution map

| Review issue | Local result |
| --- | --- |
| Firmware HTTP POST | Corrected to the `String` overload; untested. |
| Migration transaction conflict | Proposal no longer owns a transaction; the runner owns one transaction and rejects embedded control statements. |
| Rollback | Data-preserving rollback draft added; untested. |
| Device permissions | Direct device table policies and public RPC execution are revoked in the proposal; the broad subjects policy is role-gated. |
| Return-after-absence | Review is durable and blocks a new PRESENT until the existing Direction authorization is consumed. |
| Website and ESP32 warnings | Review states are shown in Direction, teacher, parent, immediate device feedback, and queue-sync feedback. |
| credential_hash | Nullable for Auth-managed devices; the password is never copied there. |
| Mapping version | Device configuration UUID rotates on mapping changes and is stored with queued events. |
| Hosted/local website sync | Local hosted snapshots were refreshed; publication remains separately authorized. |
| NOT_RECORDED | Device leaves the row unchanged and sends a Direction review receipt. |
| Permanent queue errors | Durable permanent responses are quarantined so later events can continue; old queue bytes are retained under legacy_state. |
