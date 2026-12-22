-- SMART SCHOOL post-migration verification
-- Read-only checks for migrations 20261220000100 through 20261220000600.
-- Run with a database role that can read the relevant PostgreSQL catalogs and
-- supabase_migrations.schema_migrations. Every statement in this file is SELECT.
-- No query here applies a migration, writes rows, or provisions a device.

-- 1. Migration history
-- Expected: all six versions are present with the exact names shown below.
WITH expected(version, name) AS (
  VALUES
    ('20261220000100', 'device_attendance_edge'),
    ('20261220000200', 'restrict_rls_auto_enable'),
    ('20261220000300', 'fingerprint_enrollment'),
    ('20261220000400', 'fingerprint_enrollment_recovery'),
    ('20261220000500', 'fingerprint_enrollment_review'),
    ('20261220000600', 'fingerprint_pilot_allowlist')
)
SELECT
  e.version,
  e.name AS expected_name,
  m.version IS NOT NULL AS applied,
  m.name AS recorded_name
FROM expected e
LEFT JOIN supabase_migrations.schema_migrations m
  ON m.version = e.version
ORDER BY e.version;

-- 2. Columns added by the device attendance migration
-- Expected: every row has matches_expected = true.
WITH expected(table_name, column_name, data_type, is_nullable) AS (
  VALUES
    ('registered_devices', 'configuration_version', 'uuid', 'NO'),
    ('registered_devices', 'max_offline_seconds', 'integer', 'NO'),
    ('registered_devices', 'attendance_enabled', 'boolean', 'NO'),
    ('registered_devices', 'last_time_request_at', 'timestamp with time zone', 'YES'),
    ('device_scan_events', 'configuration_version', 'uuid', 'YES'),
    ('device_scan_events', 'scanned_at', 'timestamp with time zone', 'YES')
)
SELECT
  e.table_name,
  e.column_name,
  c.data_type AS actual_type,
  c.is_nullable AS actual_nullable,
  c.column_name IS NOT NULL
    AND c.data_type = e.data_type
    AND c.is_nullable = e.is_nullable AS matches_expected
FROM expected e
LEFT JOIN information_schema.columns c
  ON c.table_schema = 'public'
 AND c.table_name = e.table_name
 AND c.column_name = e.column_name
ORDER BY e.table_name, e.column_name;

-- 3. RPC existence, execution grants, and security mode
-- Expected: the two new RPCs exist, are SECURITY INVOKER, and are executable
-- by service_role only. The legacy RPC must not be executable by anon or
-- authenticated. public_execute checks a direct PUBLIC ACL entry.
WITH expected(
  signature,
  service_role_expected,
  anon_expected,
  authenticated_expected,
  invoker_expected
) AS (
  VALUES
    ('public.service_get_device_time(uuid,text)', true, false, false, true),
    ('public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid)', true, false, false, true),
    ('public.device_submit_fingerprint_attendance(text,smallint,uuid)', NULL::boolean, false, false, NULL::boolean)
), resolved AS (
  SELECT
    signature,
    service_role_expected,
    anon_expected,
    authenticated_expected,
    invoker_expected,
    to_regprocedure(signature)::oid AS function_oid
  FROM expected
)
SELECT
  r.signature,
  p.oid IS NOT NULL AS function_exists,
  r.service_role_expected,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE has_function_privilege('service_role', p.oid, 'EXECUTE')
  END AS service_role_execute,
  r.anon_expected,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE has_function_privilege('anon', p.oid, 'EXECUTE')
  END AS anon_execute,
  r.authenticated_expected,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE has_function_privilege('authenticated', p.oid, 'EXECUTE')
  END AS authenticated_execute,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE COALESCE((
         SELECT bool_or(a.grantee = 0 AND a.privilege_type = 'EXECUTE')
         FROM aclexplode(COALESCE(p.proacl, acldefault('f', p.proowner))) a
       ), false)
  END AS public_execute,
  r.invoker_expected,
  CASE WHEN p.oid IS NULL THEN NULL ELSE NOT p.prosecdef END AS security_invoker
FROM resolved r
LEFT JOIN pg_proc p ON p.oid = r.function_oid
ORDER BY r.signature;

-- 4. Configuration-version and serialization trigger installation
-- Expected: all seven triggers exist and enabled_code is O (normal/origin).
-- Review each returned definition for the expected timing and statement/row
-- scope: four statement-level BEFORE gates and three row-level AFTER triggers.
WITH expected(table_name, trigger_name, expected_timing) AS (
  VALUES
    ('registered_devices', 'device_configuration_gate', 'BEFORE STATEMENT'),
    ('fingerprint_template_mappings', 'device_configuration_gate', 'BEFORE STATEMENT'),
    ('students', 'device_configuration_gate', 'BEFORE STATEMENT'),
    ('lessons', 'device_configuration_gate', 'BEFORE STATEMENT'),
    ('fingerprint_template_mappings', 'fingerprint_mapping_configuration_version', 'AFTER ROW'),
    ('lessons', 'lesson_configuration_version', 'AFTER ROW'),
    ('students', 'student_configuration_version', 'AFTER ROW')
)
SELECT
  e.table_name,
  e.trigger_name,
  e.expected_timing,
  t.oid IS NOT NULL AS trigger_exists,
  t.tgenabled AS enabled_code,
  pg_get_triggerdef(t.oid, true) AS definition
FROM expected e
LEFT JOIN pg_trigger t
  ON t.tgrelid = to_regclass(format('public.%I', e.table_name))
 AND t.tgname = e.trigger_name
 AND NOT t.tgisinternal
ORDER BY e.table_name, e.trigger_name;

-- 5. RLS remains enabled on device and policy-sensitive tables
-- Expected: all tables exist and rls_enabled is true.
WITH expected(table_name) AS (
  VALUES
    ('registered_devices'),
    ('fingerprint_template_mappings'),
    ('device_scan_events'),
    ('students'),
    ('lessons'),
    ('lesson_occurrences'),
    ('attendance'),
    ('entry_holds'),
    ('attendance_corrections'),
    ('subjects')
)
SELECT
  e.table_name,
  c.oid IS NOT NULL AS table_exists,
  c.relrowsecurity AS rls_enabled
FROM expected e
LEFT JOIN pg_class c
  ON c.oid = to_regclass(format('public.%I', e.table_name))
ORDER BY e.table_name;

-- 6. Device-specific authenticated policies removed by migration 00100
-- Expected: every row has is_absent = true.
WITH expected(table_name, policy_name) AS (
  VALUES
    ('registered_devices', 'device_registry_self_read'),
    ('fingerprint_template_mappings', 'fingerprint_mapping_self_read'),
    ('students', 'students_device_mapping_read'),
    ('lessons', 'lessons_device_class_read'),
    ('lesson_occurrences', 'occurrences_device_class_read'),
    ('lesson_occurrences', 'occurrences_device_class_insert'),
    ('attendance', 'attendance_device_mapping_read'),
    ('attendance', 'attendance_device_mapping_insert'),
    ('device_scan_events', 'device_scan_events_self_access'),
    ('entry_holds', 'entry_holds_device_mapping_read'),
    ('attendance_corrections', 'corrections_device_mapping_read')
)
SELECT
  e.table_name,
  e.policy_name,
  p.policyname IS NULL AS is_absent
FROM expected e
LEFT JOIN pg_policies p
  ON p.schemaname = 'public'
 AND p.tablename = e.table_name
 AND p.policyname = e.policy_name
ORDER BY e.table_name, e.policy_name;

-- 7. Replacement subjects_read policy
-- Expected: exactly one row with matches_expected = true.
SELECT
  policyname,
  cmd,
  roles,
  qual,
  policyname = 'subjects_read'
    AND cmd = 'SELECT'
    AND 'authenticated'::name = ANY(roles)
    AND (position('private.current_role' IN COALESCE(qual, '')) > 0
      OR position('private."current_role"' IN COALESCE(qual, '')) > 0)
    AND position('DIRECTION' IN COALESCE(qual, '')) > 0
    AND position('TEACHER' IN COALESCE(qual, '')) > 0
    AND position('PARENT' IN COALESCE(qual, '')) > 0 AS matches_expected
FROM pg_policies
WHERE schemaname = 'public'
  AND tablename = 'subjects'
  AND policyname = 'subjects_read';

-- 8. Table and column privileges
-- Expected: anon and authenticated have no SELECT/INSERT/UPDATE/DELETE on the
-- three device tables. authenticated also has no INSERT on attendance or
-- lesson_occurrences. The five listed registered_devices columns should not
-- be selectable by authenticated through column-level grants.
WITH expected(table_name) AS (
  VALUES
    ('registered_devices'),
    ('fingerprint_template_mappings'),
    ('device_scan_events')
), roles(role_name) AS (
  VALUES ('anon'), ('authenticated')
)
SELECT
  e.table_name,
  r.role_name,
  has_table_privilege(r.role_name, format('public.%I', e.table_name), 'SELECT') AS can_select,
  has_table_privilege(r.role_name, format('public.%I', e.table_name), 'INSERT') AS can_insert,
  has_table_privilege(r.role_name, format('public.%I', e.table_name), 'UPDATE') AS can_update,
  has_table_privilege(r.role_name, format('public.%I', e.table_name), 'DELETE') AS can_delete
FROM expected e
CROSS JOIN roles r
ORDER BY e.table_name, r.role_name;

SELECT
  has_table_privilege('authenticated', 'public.attendance', 'INSERT') AS authenticated_can_insert_attendance,
  has_table_privilege('authenticated', 'public.lesson_occurrences', 'INSERT') AS authenticated_can_insert_occurrence;

WITH expected(column_name) AS (
  VALUES
    ('device_id'),
    ('class_id'),
    ('auth_user_id'),
    ('active'),
    ('revoked_at')
)
SELECT
  column_name,
  has_column_privilege('authenticated', 'public.registered_devices', column_name, 'SELECT') AS authenticated_can_select
FROM expected
ORDER BY column_name;

-- Expected: this query returns no rows because migration 00100 revoked every
-- direct PUBLIC privilege on these device tables.
SELECT
  c.relname AS table_name,
  a.privilege_type
FROM pg_class c
JOIN pg_namespace n ON n.oid = c.relnamespace
CROSS JOIN LATERAL aclexplode(COALESCE(c.relacl, acldefault('r', c.relowner))) a
WHERE n.nspname = 'public'
  AND c.relname IN ('registered_devices', 'fingerprint_template_mappings', 'device_scan_events')
  AND a.grantee = 0
ORDER BY c.relname, a.privilege_type;

-- 9. Configuration-rotation trigger function ACLs
-- Expected: each function exists and is not executable by PUBLIC, anon,
-- authenticated, or service_role. Trigger invocation itself remains installed.
WITH expected(signature) AS (
  VALUES
    ('public.rotate_device_configuration_version()'),
    ('public.rotate_class_configuration_version()'),
    ('public.rotate_student_configuration_version()')
), resolved AS (
  SELECT signature, to_regprocedure(signature)::oid AS function_oid
  FROM expected
)
SELECT
  r.signature,
  p.oid IS NOT NULL AS function_exists,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('anon', p.oid, 'EXECUTE') END AS anon_execute,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('authenticated', p.oid, 'EXECUTE') END AS authenticated_execute,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('service_role', p.oid, 'EXECUTE') END AS service_role_execute,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE COALESCE((
         SELECT bool_or(a.grantee = 0 AND a.privilege_type = 'EXECUTE')
         FROM aclexplode(COALESCE(p.proacl, acldefault('f', p.proowner))) a
       ), false)
  END AS public_execute
FROM resolved r
LEFT JOIN pg_proc p ON p.oid = r.function_oid
ORDER BY r.signature;

-- 10. Platform helper ACL changed by migration 00200
-- Expected: if public.rls_auto_enable() exists, all three execute columns are
-- false. If the platform function is absent, function_exists is false and the
-- guarded migration correctly had nothing to change.
WITH f AS (
  SELECT to_regprocedure('public.rls_auto_enable()')::oid AS function_oid
)
SELECT
  p.oid IS NOT NULL AS function_exists,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('anon', p.oid, 'EXECUTE') END AS anon_execute,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('authenticated', p.oid, 'EXECUTE') END AS authenticated_execute,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE COALESCE((
         SELECT bool_or(a.grantee = 0 AND a.privilege_type = 'EXECUTE')
         FROM aclexplode(COALESCE(p.proacl, acldefault('f', p.proowner))) a
       ), false)
  END AS public_execute
FROM f
LEFT JOIN pg_proc p ON p.oid = f.function_oid;

-- 11. Enrollment objects created by migrations 00300 through 00500
-- Expected: every row has table_exists = true.
WITH expected(table_name) AS (
  VALUES
    ('fingerprint_enrollment_requests'),
    ('fingerprint_enrollment_reviews'),
    ('fingerprint_template_mappings')
)
SELECT
  e.table_name,
  c.oid IS NOT NULL AS table_exists,
  c.relrowsecurity AS rls_enabled
FROM expected e
LEFT JOIN pg_class c ON c.oid = to_regclass('public.' || e.table_name)
ORDER BY e.table_name;

-- 12. Enrollment service functions and their grants
-- Expected: every function exists, and anon_execute / authenticated_execute /
-- public_execute are false for all of them. Only service_role may execute.
WITH expected(signature) AS (
  VALUES
    ('public.service_start_fingerprint_enrollment(uuid,text,text)'),
    ('public.service_get_fingerprint_enrollment_status(uuid,uuid)'),
    ('public.service_claim_fingerprint_enrollment(uuid,text)'),
    ('public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint)'),
    ('public.service_fail_fingerprint_enrollment(uuid,text,uuid,text)'),
    ('public.service_get_latest_fingerprint_enrollment(uuid,text,text)'),
    ('public.service_check_fingerprint_enrollment_duplicate(uuid,text,uuid,smallint)'),
    ('public.service_resolve_fingerprint_enrollment_review(uuid,uuid,text,text)'),
    ('public.service_open_fingerprint_enrollment_review(text,uuid,smallint,text)'),
    ('public.pilot_template_limit(text)'),
    ('public.enforce_fingerprint_template_limit()')
), resolved AS (
  SELECT signature, to_regprocedure(signature)::oid AS function_oid
  FROM expected
)
SELECT
  r.signature,
  p.oid IS NOT NULL AS function_exists,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('anon', p.oid, 'EXECUTE') END AS anon_execute,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('authenticated', p.oid, 'EXECUTE') END AS authenticated_execute,
  CASE WHEN p.oid IS NULL THEN NULL ELSE has_function_privilege('service_role', p.oid, 'EXECUTE') END AS service_role_execute,
  CASE WHEN p.oid IS NULL THEN NULL
       ELSE COALESCE((
         SELECT bool_or(a.grantee = 0 AND a.privilege_type = 'EXECUTE')
         FROM aclexplode(COALESCE(p.proacl, acldefault('f', p.proowner))) a
       ), false)
  END AS public_execute
FROM resolved r
LEFT JOIN pg_proc p ON p.oid = r.function_oid
ORDER BY r.signature;

-- 13. Direct table access stays closed
-- Expected: can_select is false for authenticated on both enrollment tables, so
-- the dashboard must go through the service functions.
WITH expected(table_name) AS (
  VALUES
    ('fingerprint_enrollment_requests'),
    ('fingerprint_enrollment_reviews')
)
SELECT
  e.table_name,
  CASE WHEN c.oid IS NULL THEN NULL ELSE has_table_privilege('authenticated', c.oid, 'SELECT') END AS authenticated_select,
  CASE WHEN c.oid IS NULL THEN NULL ELSE has_table_privilege('anon', c.oid, 'SELECT') END AS anon_select,
  CASE WHEN c.oid IS NULL THEN NULL ELSE has_table_privilege('service_role', c.oid, 'SELECT') END AS service_role_select
FROM expected e
LEFT JOIN pg_class c ON c.oid = to_regclass('public.' || e.table_name)
ORDER BY e.table_name;

-- 14. Review constraints and the single-open-review guarantee
-- Expected: both constraints exist and the partial unique index is present.
SELECT
  conname AS constraint_name,
  conrelid::regclass AS table_name
FROM pg_constraint
WHERE conrelid = 'public.fingerprint_enrollment_reviews'::regclass
  AND conname IN (
    'fingerprint_enrollment_review_state_valid',
    'fingerprint_enrollment_reviews_failure_code_check'
  )
ORDER BY conname;

SELECT
  indexname,
  indexdef
FROM pg_indexes
WHERE schemaname = 'public'
  AND tablename = 'fingerprint_enrollment_reviews'
ORDER BY indexname;

-- 15. No enrollment request may be both open and reviewed
-- Expected: open_reviews_without_failure = 0.
SELECT
  count(*) FILTER (WHERE failure_code IS NULL) AS open_reviews_without_failure,
  count(*) FILTER (WHERE status = 'OPEN') AS open_reviews,
  count(*) AS total_reviews
FROM public.fingerprint_enrollment_reviews;

-- 16. Pilot allowlist table and helper created by migration 00600
-- Expected: table_exists = true, rls_enabled = true, and the helper exists.
WITH expected(table_name) AS (
  VALUES ('fingerprint_pilot_students')
)
SELECT
  e.table_name,
  c.oid IS NOT NULL AS table_exists,
  c.relrowsecurity AS rls_enabled
FROM expected e
LEFT JOIN pg_class c ON c.oid = to_regclass('public.' || e.table_name)
ORDER BY e.table_name;

SELECT
  to_regprocedure('public.pilot_template_limit(text)') IS NOT NULL AS limit_function_exists,
  to_regprocedure('public.enforce_fingerprint_template_limit()') IS NOT NULL AS trigger_function_exists;

-- 17. Allowlist access is service_role only
-- Expected: authenticated_select and anon_select are false; service_role_select
-- is true. The pilot table must never be readable from the browser.
SELECT
  has_table_privilege('authenticated', 'public.fingerprint_pilot_students', 'SELECT') AS authenticated_select,
  has_table_privilege('anon', 'public.fingerprint_pilot_students', 'SELECT') AS anon_select,
  has_table_privilege('service_role', 'public.fingerprint_pilot_students', 'SELECT') AS service_role_select;

SELECT
  has_function_privilege('anon', 'public.pilot_template_limit(text)', 'EXECUTE') AS anon_execute,
  has_function_privilege('authenticated', 'public.pilot_template_limit(text)', 'EXECUTE') AS authenticated_execute,
  has_function_privilege('service_role', 'public.pilot_template_limit(text)', 'EXECUTE') AS service_role_execute;

-- 18. Five-template trigger installed on the mapping table
-- Expected: exactly one row for fingerprint_template_student_limit with the
-- correct function.
SELECT
  t.tgname AS trigger_name,
  p.proname AS function_name,
  t.tgenabled AS enabled
FROM pg_trigger t
JOIN pg_proc p ON p.oid = t.tgfoid
WHERE t.tgrelid = 'public.fingerprint_template_mappings'::regclass
  AND NOT t.tgisinternal
ORDER BY t.tgname;

-- 19. Pilot allowlist contents (operator state, not a schema check)
-- Expected BEFORE enrollment is authorized: 0 rows, which fail-closed refuses
-- every start. Expected AFTER an operator confirms the two stable IDs: exactly
-- two enabled, non-revoked rows, each with max_templates = 5. Do not populate
-- this from a display name or a local SQLite ID.
SELECT
  student_id,
  max_templates,
  enabled,
  revoked_at,
  note
FROM public.fingerprint_pilot_students
ORDER BY student_id;

SELECT
  count(*) FILTER (WHERE enabled AND revoked_at IS NULL) AS active_pilot_students
FROM public.fingerprint_pilot_students;
