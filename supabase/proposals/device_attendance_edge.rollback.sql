-- SAFE LOCAL ROLLBACK DRAFT
-- Transaction ownership: tools/apply-supabase-migration.mjs. No BEGIN/COMMIT here.
-- This stops the new device path and preserves every attendance and receipt row.
-- It deliberately does not restore the old direct-write policies or old RPC grant.
-- Safety: set a single explicit device id in the session before running this
-- script. A missing setting aborts instead of disabling every registered device.

do $$
declare target_device text := current_setting('app.smart_school_rollback_device_id', true);
begin
  if target_device is null or target_device = '' then
    raise exception 'Set app.smart_school_rollback_device_id to the one approved device before rollback';
  end if;
  update public.registered_devices
  set attendance_enabled=false, active=false, revoked_at=coalesce(revoked_at, pg_catalog.clock_timestamp())
  where device_id=target_device;
  if not found then raise exception 'Approved rollback device was not found: %',target_device; end if;
end $$;

revoke all on function public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid)
  from public,anon,authenticated,service_role;
revoke all on function public.service_get_device_time(uuid,text)
  from public,anon,authenticated,service_role;

drop trigger if exists fingerprint_mapping_configuration_version on public.fingerprint_template_mappings;
drop trigger if exists lesson_configuration_version on public.lessons;
drop trigger if exists student_configuration_version on public.students;
drop function if exists public.rotate_device_configuration_version();
drop function if exists public.rotate_class_configuration_version();
drop function if exists public.rotate_student_configuration_version();
drop trigger if exists device_configuration_gate on public.registered_devices;
drop trigger if exists device_configuration_gate on public.fingerprint_template_mappings;
drop trigger if exists device_configuration_gate on public.students;
drop trigger if exists device_configuration_gate on public.lessons;
drop function if exists public.serialize_device_configuration_changes();
drop function if exists public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid);
drop function if exists public.service_get_device_time(uuid,text);

-- Keep configuration_version, scanned_at, response_payload and scan receipts in place.
-- They are the audit trail for the stopped deployment and can be removed only by
-- a separate, explicitly approved cleanup after an export and retention review.
