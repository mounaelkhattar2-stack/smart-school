-- REVIEW DRAFT: do not apply until approved, backed up and tested in a disposable DB.
-- Depends on the installed fingerprint_device_attendance migration. The hosted
-- history uses 20261219151209 while the local file uses 20261216000100. Reconcile
-- those versions before using db push; never replay the entire migration chain.
-- Transaction ownership: tools/apply-supabase-migration.mjs. No BEGIN/COMMIT here.

-- Auth is the only device credential. The legacy column is retained for old data,
-- but new Auth-managed devices do not need a password hash.
alter table public.registered_devices alter column credential_hash drop not null;
alter table public.registered_devices
  add column if not exists configuration_version uuid not null default gen_random_uuid(),
  add column if not exists max_offline_seconds integer not null default 432000,
  add column if not exists attendance_enabled boolean not null default true,
  add column if not exists last_time_request_at timestamptz;
alter table public.device_scan_events
  add column if not exists configuration_version uuid;
alter table public.device_scan_events
  add column if not exists scanned_at timestamptz;
create index if not exists device_scan_events_received_idx
  on public.device_scan_events(device_id, received_at desc);
create index if not exists device_scan_events_pending_idx
  on public.device_scan_events(device_id, result, received_at desc);

create or replace function public.rotate_device_configuration_version()
returns trigger language plpgsql security definer set search_path = '' as $$
begin
  if tg_op='DELETE' then
    update public.registered_devices set configuration_version=gen_random_uuid() where device_id=old.device_id;
    return old;
  end if;
  if tg_op='INSERT' then
    update public.registered_devices set configuration_version=gen_random_uuid() where device_id=new.device_id;
    return new;
  end if;
  if old.student_id is distinct from new.student_id or old.template_id is distinct from new.template_id
     or old.active is distinct from new.active or old.revoked_at is distinct from new.revoked_at then
    update public.registered_devices set configuration_version=gen_random_uuid() where device_id=new.device_id;
  end if;
  return new;
end; $$;
create or replace function public.rotate_class_configuration_version()
returns trigger language plpgsql security definer set search_path = '' as $$
begin
  if tg_op='DELETE' then
    update public.registered_devices set configuration_version=gen_random_uuid() where class_id=old.class_id;
    return old;
  end if;
  if tg_op='INSERT' then
    update public.registered_devices set configuration_version=gen_random_uuid() where class_id=new.class_id;
    return new;
  end if;
  if old.class_id is distinct from new.class_id or old.day is distinct from new.day
     or old.slot_code is distinct from new.slot_code or old.start_time is distinct from new.start_time
     or old.end_time is distinct from new.end_time or old.is_active is distinct from new.is_active then
    update public.registered_devices set configuration_version=gen_random_uuid()
      where class_id=old.class_id or class_id=new.class_id;
  end if;
  return new;
end; $$;
create or replace function public.rotate_student_configuration_version()
returns trigger language plpgsql security definer set search_path = '' as $$
begin
  if tg_op='DELETE' then
    update public.registered_devices set configuration_version=gen_random_uuid() where class_id=old.class_id;
    return old;
  end if;
  if tg_op='INSERT' then
    update public.registered_devices set configuration_version=gen_random_uuid() where class_id=new.class_id;
    return new;
  end if;
  if old.class_id is distinct from new.class_id or old.status is distinct from new.status then
    update public.registered_devices set configuration_version=gen_random_uuid()
      where class_id=old.class_id or class_id=new.class_id;
  end if;
  return new;
end; $$;
create or replace function public.serialize_device_configuration_changes()
returns trigger language plpgsql security invoker set search_path = '' as $$
begin
  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  return null;
end; $$;
drop trigger if exists device_configuration_gate on public.registered_devices;
create trigger device_configuration_gate before insert or update or delete on public.registered_devices
for each statement execute function public.serialize_device_configuration_changes();
drop trigger if exists device_configuration_gate on public.fingerprint_template_mappings;
create trigger device_configuration_gate before insert or update or delete on public.fingerprint_template_mappings
for each statement execute function public.serialize_device_configuration_changes();
drop trigger if exists device_configuration_gate on public.students;
create trigger device_configuration_gate before insert or update or delete on public.students
for each statement execute function public.serialize_device_configuration_changes();
drop trigger if exists device_configuration_gate on public.lessons;
create trigger device_configuration_gate before insert or update or delete on public.lessons
for each statement execute function public.serialize_device_configuration_changes();
drop trigger if exists fingerprint_mapping_configuration_version on public.fingerprint_template_mappings;
create trigger fingerprint_mapping_configuration_version
after insert or update or delete on public.fingerprint_template_mappings
for each row execute function public.rotate_device_configuration_version();
drop trigger if exists lesson_configuration_version on public.lessons;
create trigger lesson_configuration_version after insert or update or delete on public.lessons
for each row execute function public.rotate_class_configuration_version();
drop trigger if exists student_configuration_version on public.students;
create trigger student_configuration_version after insert or update or delete on public.students
for each row execute function public.rotate_student_configuration_version();

-- Only the Edge Function's server client may invoke the new transaction.
-- The former invoker path exposed independent writes that bypassed RPC checks.
revoke execute on function public.device_submit_fingerprint_attendance(text,smallint,uuid) from public,anon,authenticated;
drop policy if exists device_registry_self_read on public.registered_devices;
drop policy if exists fingerprint_mapping_self_read on public.fingerprint_template_mappings;
drop policy if exists students_device_mapping_read on public.students;
drop policy if exists lessons_device_class_read on public.lessons;
drop policy if exists occurrences_device_class_read on public.lesson_occurrences;
drop policy if exists occurrences_device_class_insert on public.lesson_occurrences;
drop policy if exists attendance_device_mapping_read on public.attendance;
drop policy if exists attendance_device_mapping_insert on public.attendance;
drop policy if exists device_scan_events_self_access on public.device_scan_events;
drop policy if exists entry_holds_device_mapping_read on public.entry_holds;
drop policy if exists corrections_device_mapping_read on public.attendance_corrections;
revoke all on public.registered_devices,public.fingerprint_template_mappings,public.device_scan_events from public,anon,authenticated;
revoke select(device_id,class_id,auth_user_id,active,revoked_at) on public.registered_devices from authenticated;
revoke insert on public.attendance,public.lesson_occurrences from authenticated;
-- A device Auth account has no ACTIVE profile, so the broad legacy subjects policy
-- must not make subjects a free authenticated read for that account.
drop policy if exists subjects_read on public.subjects;
create policy subjects_read on public.subjects for select to authenticated
  using((select private.current_role()) in ('DIRECTION','TEACHER','PARENT'));
revoke all on function public.rotate_device_configuration_version() from public,anon,authenticated,service_role;
revoke all on function public.rotate_class_configuration_version() from public,anon,authenticated,service_role;
revoke all on function public.rotate_student_configuration_version() from public,anon,authenticated,service_role;

-- Existing teacher/direction SECURITY DEFINER RPCs and role SELECT policies remain.
grant select on public.registered_devices,public.fingerprint_template_mappings,public.profiles,
  public.students,public.lessons,public.lesson_occurrences,public.attendance,
  public.attendance_corrections,public.entry_holds,public.entry_decisions,public.attendance_authorizations to service_role;
grant update on public.registered_devices,public.students,public.lessons,public.fingerprint_template_mappings,public.lesson_occurrences,public.entry_holds,public.entry_decisions to service_role; -- required for FOR UPDATE
 grant select,insert,update on public.device_scan_events to service_role;
grant insert on public.lesson_occurrences,public.attendance,public.audit_log,public.entry_holds,public.attendance_authorizations,public.entry_decision_events to service_role;

create or replace function public.service_get_device_time(p_auth_user_id uuid,p_device_id text)
returns jsonb language plpgsql security invoker set search_path = '' as $$
declare d public.registered_devices%rowtype; now_at timestamptz := pg_catalog.clock_timestamp();
begin
  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  select * into d from public.registered_devices where device_id=p_device_id and auth_user_id=p_auth_user_id
    and active and revoked_at is null for update;
  if not found then raise exception 'Device not authorized' using errcode='42501'; end if;
  if d.last_time_request_at is not null and d.last_time_request_at > now_at - interval '5 seconds' then
    return jsonb_build_object('result','UNAVAILABLE','message_key','RATE_LIMITED');
  end if;
  update public.registered_devices set last_time_request_at=now_at where device_id=d.device_id;
  return jsonb_build_object('result','OK','server_epoch',floor(extract(epoch from now_at))::bigint,
    'configuration_version',d.configuration_version);
end; $$;
revoke all on function public.service_get_device_time(uuid,text) from public,anon,authenticated;
grant execute on function public.service_get_device_time(uuid,text) to service_role;

create or replace function public.service_submit_device_attendance(
  p_auth_user_id uuid, p_device_id text, p_template_id smallint,
  p_event_id uuid, p_scanned_at timestamptz, p_configuration_version uuid
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  mapping public.fingerprint_template_mappings%rowtype;
  student public.students%rowtype;
  lesson public.lessons%rowtype;
  occurrence public.lesson_occurrences%rowtype;
  previous_event public.device_scan_events%rowtype;
  att public.attendance%rowtype;
  received timestamptz := pg_catalog.clock_timestamp();
  local_scan timestamp;
  scan_date date;
  scan_day text;
  event_key text;
  matches integer;
  recent_count integer;
  previous_id text;
  previous_lesson text;
  previous_date date;
  hold public.entry_holds%rowtype;
  prior_absence public.attendance%rowtype;
  approval public.entry_decisions%rowtype;
  previous_status text := 'UNKNOWN';
  effective_status text;
  review boolean := false;
  result_code text := 'REJECTED';
  reason text;
  response jsonb;
begin
  if p_auth_user_id is null or p_device_id is null or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$'
     or p_template_id is null or p_template_id not between 1 and 127 or p_event_id is null
     or p_configuration_version is null or p_scanned_at is null or not isfinite(p_scanned_at) then
    raise exception 'Invalid request' using errcode='22023';
  end if;
  perform pg_catalog.pg_advisory_xact_lock(1935897196, 1);
  -- Actor ID comes exclusively from Auth.getUser in the Edge Function.
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles where id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  event_key := p_device_id||':'||p_event_id::text;
  select * into previous_event from public.device_scan_events where event_id=event_key;
  if found then
    if previous_event.template_id is distinct from p_template_id or previous_event.scanned_at is distinct from p_scanned_at
      or previous_event.configuration_version is distinct from p_configuration_version then
      return jsonb_build_object('result','REJECTED','message_key','EVENT_ID_CONFLICT',
        'event_id',p_event_id,'durably_recorded',false,'permanent_error',true);
    end if;
    if previous_event.response_payload is null or not (previous_event.response_payload ? 'durably_recorded') then
      return jsonb_build_object('result','REJECTED','message_key','LEGACY_RECEIPT_REVIEW',
        'event_id',p_event_id,'durably_recorded',false,'permanent_error',true);
    end if;
    return previous_event.response_payload;
  end if;
  -- Serialized per device by the registry row lock; retries bypass this limit.
  select count(*) into recent_count from public.device_scan_events
    where device_id=p_device_id and received_at>received-interval '1 minute';
  if recent_count>=120 then
    return jsonb_build_object('result','UNAVAILABLE','message_key','RATE_LIMITED','event_id',p_event_id);
  end if;
  insert into public.device_scan_events(event_id,device_id,card_uid,template_id,scanned_at,configuration_version,received_at,result)
    values(event_key,p_device_id,'FP:'||p_template_id,p_template_id,p_scanned_at,p_configuration_version,received,'PROCESSING');

  <<process_scan>>
  begin
    if not device.attendance_enabled then
      reason := 'DEVICE_ATTENDANCE_DISABLED'; review := true; exit process_scan;
    end if;
    if p_configuration_version is distinct from device.configuration_version then
      reason := 'CONFIGURATION_CHANGED_REVIEW'; review := true; exit process_scan;
    end if;
    if p_scanned_at>received or p_scanned_at<received-make_interval(secs=>device.max_offline_seconds) then
      reason := 'SCAN_TIME_OUT_OF_RANGE'; exit process_scan;
    end if;
    select * into mapping from public.fingerprint_template_mappings
      where device_id=p_device_id and template_id=p_template_id and active and revoked_at is null for share;
    if not found then reason := 'UNKNOWN_TEMPLATE'; exit process_scan; end if;
    if p_scanned_at<greatest(device.created_at,mapping.created_at) then
      reason := 'SCAN_PREDATES_REGISTRATION'; exit process_scan;
    end if;
    select * into student from public.students
      where student_id=mapping.student_id and class_id=device.class_id and status='Actif' for share;
    if not found then reason := 'INACTIVE_OR_OUT_OF_SCOPE_STUDENT'; exit process_scan; end if;
    local_scan := timezone('Africa/Casablanca',p_scanned_at);
    scan_date := local_scan::date;
    scan_day := case extract(isodow from scan_date)::integer
      when 1 then 'Lundi' when 2 then 'Mardi' when 3 then 'Mercredi' when 4 then 'Jeudi'
      when 5 then 'Vendredi' when 6 then 'Samedi' else 'Dimanche' end;
    select count(*) into matches from public.lessons l
      where l.class_id=device.class_id and l.is_active and l.day=scan_day
        and l.start_time::time<=local_scan::time and local_scan::time<l.end_time::time;
    if matches<>1 then
      reason := case when matches=0 then 'NO_ACTIVE_LESSON' else 'AMBIGUOUS_ACTIVE_LESSON' end;
      exit process_scan;
    end if;
    select * into lesson from public.lessons l
      where l.class_id=device.class_id and l.is_active and l.day=scan_day
        and l.start_time::time<=local_scan::time and local_scan::time<l.end_time::time for share;
    insert into public.lesson_occurrences(occurrence_id,lesson_id,lesson_date,starts_at,ends_at)
      values(lesson.lesson_id||'::'||scan_date::text,lesson.lesson_id,scan_date,
        (scan_date+lesson.start_time::time) at time zone 'Africa/Casablanca',
        (scan_date+lesson.end_time::time) at time zone 'Africa/Casablanca')
      on conflict(lesson_id,lesson_date) do nothing;
    select * into occurrence from public.lesson_occurrences
      where lesson_id=lesson.lesson_id and lesson_date=scan_date for update;
    if p_scanned_at<occurrence.starts_at or p_scanned_at>=occurrence.ends_at then
      reason := 'OCCURRENCE_TIME_MISMATCH'; exit process_scan;
    end if;
    -- Find the preceding SCHEDULED session, even if no occurrence was generated.
    select l.lesson_id, (scan_date-offset_days)::date into previous_lesson,previous_date
      from generate_series(0,7) as days(offset_days) cross join public.lessons l
      where l.class_id=device.class_id and l.is_active
        and l.day=case extract(isodow from scan_date-offset_days)::integer
          when 1 then 'Lundi' when 2 then 'Mardi' when 3 then 'Mercredi' when 4 then 'Jeudi'
          when 5 then 'Vendredi' when 6 then 'Samedi' else 'Dimanche' end
        and ((scan_date-offset_days)+l.end_time::time) at time zone 'Africa/Casablanca' <= occurrence.starts_at
      order by ((scan_date-offset_days)+l.end_time::time) desc,l.lesson_id limit 1;
    select o.occurrence_id into previous_id from public.lesson_occurrences o
      where o.lesson_id=previous_lesson and o.lesson_date=previous_date;
    select coalesce((select c.corrected_status from public.attendance_corrections c
      where c.attendance_id=a.attendance_id order by c.corrected_at desc,c.correction_id desc limit 1),a.status)
      into previous_status from public.attendance a
      where a.occurrence_id=previous_id and a.student_id=student.student_id;
    if previous_status is null or previous_status not in ('PRESENT','ABSENT') then previous_status:='UNKNOWN'; end if;
    review := previous_status='ABSENT' or received-p_scanned_at>interval '5 minutes';
    select * into hold from public.entry_holds h where h.student_id=student.student_id
      and h.status='ACTIVE' order by h.created_at,h.hold_id limit 1 for update;
    select * into att from public.attendance a
      where a.occurrence_id=occurrence.occurrence_id and a.student_id=student.student_id;
    if found then
      select coalesce((select c.corrected_status from public.attendance_corrections c
        where c.attendance_id=att.attendance_id order by c.corrected_at desc,c.correction_id desc limit 1),att.status) into effective_status;
      review := review or hold.hold_id is not null or coalesce(att.access_status,'')='ENREGISTRE_A_REVOIR_DIRECTION';
      if effective_status='PRESENT' then result_code:='ALREADY_RECORDED'; reason:='ALREADY_RECORDED';
      else review:=true; reason:=case when effective_status='NOT_RECORDED' then 'NOT_RECORDED_DIRECTION_REVIEW' else 'EXISTING_ABSENCE_DIRECTION_REVIEW' end; end if;
      exit process_scan;
    end if;
    -- An absence that already has a recorded authorized return is not a new hold.
    select a.* into prior_absence from public.attendance a join public.lesson_occurrences o on o.occurrence_id=a.occurrence_id
      where a.student_id=student.student_id and o.ends_at<=occurrence.starts_at
        and coalesce((select c.corrected_status from public.attendance_corrections c
          where c.attendance_id=a.attendance_id order by c.corrected_at desc,c.correction_id desc limit 1),a.status)='ABSENT'
        and not exists(select 1 from public.attendance_authorizations z join public.entry_decisions d on d.decision_id=z.decision_id
          where d.absence_attendance_id=a.attendance_id)
      order by o.ends_at desc,a.attendance_id limit 1;
    if hold.hold_id is not null or prior_absence.attendance_id is not null then
      review:=true;
      if hold.hold_id is null then
        -- Imported absences may have no hold. Create its normal Direction request.
        insert into public.entry_holds(hold_id,student_id,absence_attendance_id,status,created_at)
          values('HOLD-'||prior_absence.attendance_id,student.student_id,prior_absence.attendance_id,'ACTIVE',received)
          on conflict(absence_attendance_id) do nothing;
        select * into hold from public.entry_holds h where h.absence_attendance_id=prior_absence.attendance_id for update;
        if hold.status is distinct from 'ACTIVE' then reason:='CLOSED_HOLD_DIRECTION_REVIEW'; exit process_scan; end if;
      end if;
      if (select count(*) from public.entry_holds h where h.student_id=student.student_id and h.status='ACTIVE')>1 then
        reason:='MULTIPLE_HOLDS_DIRECTION_REVIEW'; exit process_scan;
      end if;
      select d.* into approval from public.entry_decisions d
        join public.profiles p on p.id=d.authorized_by and p.role='DIRECTION' and p.status='ACTIVE'
        where d.absence_attendance_id=hold.absence_attendance_id and d.student_id=student.student_id
          and d.status='AUTORISEE' and d.authorized_lesson_id=lesson.lesson_id and d.authorized_lesson_date=scan_date
          and d.decided_at<=p_scanned_at
          and not exists(select 1 from public.attendance_authorizations z where z.decision_id=d.decision_id)
        order by d.decided_at desc,d.decision_id limit 1 for update of d;
      if not found then reason:='DIRECTION_APPROVAL_REQUIRED'; exit process_scan; end if;
    end if;
    insert into public.attendance(attendance_id,occurrence_id,lesson_id,lesson_date,day,slot_code,class_id,
      student_id,massar_id,student_name,teacher_id,teacher_name,subject_name,status,access_status,recorded_at,provenance)
      values('ATT-'||gen_random_uuid()::text,occurrence.occurrence_id,lesson.lesson_id,scan_date,lesson.day,
        lesson.slot_code,device.class_id,student.student_id,student.massar_id,student.full_name,
        lesson.teacher_id,lesson.teacher_name,lesson.subject_name,'PRESENT',
        case when approval.decision_id is not null then 'AUTORISE_POUR_CETTE_SEANCE'
          when review then 'ENREGISTRE_A_REVOIR_DIRECTION' else 'AUTORISE' end,received,'DEVICE_SUPABASE')
      on conflict(occurrence_id,student_id) do nothing returning * into att;
    if not found then
      -- Other producers share the unique attendance barrier; never overwrite them.
      select * into att from public.attendance
        where occurrence_id=occurrence.occurrence_id and student_id=student.student_id;
       review := true; result_code := 'REJECTED'; reason := 'EXISTING_ATTENDANCE_REVIEW';
      exit process_scan;
    end if;
    if approval.decision_id is not null then
      insert into public.attendance_authorizations(attendance_id,decision_id,approved_by,approved_at)
        values(att.attendance_id,approval.decision_id,approval.authorized_by,approval.decided_at);
      update public.entry_holds set status='CLOSED',closed_at=received,closed_by=null,
        close_reason='Retour enregistré par appareil après autorisation Direction' where hold_id=hold.hold_id;
      insert into public.entry_decision_events(event_id,decision_id,action,reason,actor_user_id,
        authorized_lesson_id,authorized_lesson_date,created_at,source)
        values(gen_random_uuid()::text,approval.decision_id,'RETOUR_EFFECTUE','Présence par appareil; autorisation liée',
          null,lesson.lesson_id,scan_date,received,'DEVICE_SUPABASE');
    end if;
    result_code := 'CONFIRMED'; reason := case when review then 'CONFIRMED_REVIEW' else 'CONFIRMED' end;
    insert into public.audit_log(event_id,actor_user_id,action,entity_type,entity_id,created_at)
      values(gen_random_uuid()::text,null,'DEVICE_ATTENDANCE_CONFIRMED','attendance',att.attendance_id,received);
  end process_scan;
  if review and result_code='REJECTED' then result_code := 'REVIEW_REQUIRED'; end if;
  response := jsonb_build_object('result',result_code,'message_key',reason,'event_id',p_event_id,
    'durably_recorded',true,'attendance_id',att.attendance_id,'previous_status',previous_status,
    'access_review',review,'permanent_error',result_code='REJECTED','configuration_version',device.configuration_version,
    'server_epoch',floor(extract(epoch from received))::bigint);
  update public.device_scan_events set student_id=student.student_id,occurrence_id=occurrence.occurrence_id,
    attendance_id=att.attendance_id,previous_session_status=previous_status,result=result_code,response_payload=response
    where event_id=event_key;
  return response;
end;
$$;
revoke all on function public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid) from public,anon,authenticated;
grant execute on function public.service_submit_device_attendance(uuid,text,smallint,uuid,timestamptz,uuid) to service_role;
