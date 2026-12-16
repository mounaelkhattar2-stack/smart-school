-- Device attendance is a server-authenticated path. The terminal never gets
-- direct table access and never receives a teacher/administrator JWT.
alter table public.registered_devices
  add column if not exists class_id text references public.classes(class_id),
  add column if not exists auth_user_id uuid unique references auth.users(id) on delete restrict;

create table if not exists public.fingerprint_template_mappings (
  device_id text not null references public.registered_devices(device_id) on delete restrict,
  template_id smallint not null check (template_id between 1 and 127),
  student_id text not null references public.students(student_id) on delete restrict,
  active boolean not null default true,
  created_at timestamptz not null default pg_catalog.clock_timestamp(),
  revoked_at timestamptz,
  primary key (device_id, template_id)
);
create unique index if not exists fingerprint_template_student_active_unique
  on public.fingerprint_template_mappings(device_id, student_id) where active;

alter table public.device_scan_events
  add column if not exists template_id smallint,
  add column if not exists attendance_id text references public.attendance(attendance_id),
  add column if not exists previous_session_status text,
  add column if not exists response_payload jsonb;

alter table public.fingerprint_template_mappings enable row level security;
alter table public.registered_devices enable row level security;
alter table public.device_scan_events enable row level security;
revoke all on public.fingerprint_template_mappings, public.device_scan_events from public, anon;
revoke all on public.registered_devices from public, anon, authenticated;
grant select(device_id,class_id,auth_user_id,active,revoked_at) on public.registered_devices to authenticated;
grant select on public.fingerprint_template_mappings to authenticated;
grant select, insert, update on public.device_scan_events to authenticated;
grant select, insert on public.lesson_occurrences, public.attendance to authenticated;

drop policy if exists device_registry_self_read on public.registered_devices;
create policy device_registry_self_read on public.registered_devices for select to authenticated
  using(auth_user_id=(select auth.uid()) and active and revoked_at is null and class_id is not null);
drop policy if exists fingerprint_mapping_self_read on public.fingerprint_template_mappings;
create policy fingerprint_mapping_self_read on public.fingerprint_template_mappings for select to authenticated
  using(active and revoked_at is null and exists(select 1 from public.registered_devices d
    where d.device_id=fingerprint_template_mappings.device_id and d.auth_user_id=(select auth.uid())
      and d.active and d.revoked_at is null and d.class_id is not null));
drop policy if exists students_device_mapping_read on public.students;
create policy students_device_mapping_read on public.students for select to authenticated
  using(exists(select 1 from public.fingerprint_template_mappings m where m.student_id=students.student_id and m.active));
drop policy if exists lessons_device_class_read on public.lessons;
create policy lessons_device_class_read on public.lessons for select to authenticated
  using(exists(select 1 from public.registered_devices d where d.auth_user_id=(select auth.uid())
    and d.active and d.revoked_at is null and d.class_id=lessons.class_id));
drop policy if exists occurrences_device_class_read on public.lesson_occurrences;
create policy occurrences_device_class_read on public.lesson_occurrences for select to authenticated
  using(exists(select 1 from public.lessons l where l.lesson_id=lesson_occurrences.lesson_id));
drop policy if exists occurrences_device_class_insert on public.lesson_occurrences;
create policy occurrences_device_class_insert on public.lesson_occurrences for insert to authenticated
  with check(lesson_date=timezone('Africa/Casablanca',pg_catalog.clock_timestamp())::date
    and exists(select 1 from public.lessons l where l.lesson_id=lesson_occurrences.lesson_id
      and l.is_active and starts_at=(lesson_date+l.start_time::time) at time zone 'Africa/Casablanca'
      and ends_at=(lesson_date+l.end_time::time) at time zone 'Africa/Casablanca'
      and starts_at<=pg_catalog.clock_timestamp() and ends_at>pg_catalog.clock_timestamp()));
drop policy if exists attendance_device_mapping_read on public.attendance;
create policy attendance_device_mapping_read on public.attendance for select to authenticated
  using(exists(select 1 from public.fingerprint_template_mappings m where m.student_id=attendance.student_id and m.active));
drop policy if exists attendance_device_mapping_insert on public.attendance;
create policy attendance_device_mapping_insert on public.attendance for insert to authenticated
  with check(status='PRESENT' and provenance='DEVICE_SUPABASE'
    and exists(select 1 from public.registered_devices d where d.auth_user_id=(select auth.uid())
      and d.active and d.revoked_at is null and d.class_id=attendance.class_id)
    and exists(select 1 from public.fingerprint_template_mappings m
      where m.student_id=attendance.student_id and m.active)
    and exists(select 1 from public.lesson_occurrences o join public.lessons l on l.lesson_id=o.lesson_id
      where o.occurrence_id=attendance.occurrence_id and l.class_id=attendance.class_id and l.is_active
        and o.lesson_date=attendance.lesson_date and o.lesson_date=timezone('Africa/Casablanca',pg_catalog.clock_timestamp())::date
        and o.starts_at<=pg_catalog.clock_timestamp() and o.ends_at>pg_catalog.clock_timestamp()));
drop policy if exists device_scan_events_self_access on public.device_scan_events;
create policy device_scan_events_self_access on public.device_scan_events for all to authenticated
  using(exists(select 1 from public.registered_devices d where d.device_id=device_scan_events.device_id
    and d.auth_user_id=(select auth.uid()) and d.active and d.revoked_at is null))
  with check(exists(select 1 from public.registered_devices d where d.device_id=device_scan_events.device_id
    and d.auth_user_id=(select auth.uid()) and d.active and d.revoked_at is null));
drop policy if exists entry_holds_device_mapping_read on public.entry_holds;
create policy entry_holds_device_mapping_read on public.entry_holds for select to authenticated
  using(exists(select 1 from public.fingerprint_template_mappings m where m.student_id=entry_holds.student_id and m.active));
drop policy if exists corrections_device_mapping_read on public.attendance_corrections;
create policy corrections_device_mapping_read on public.attendance_corrections for select to authenticated
  using(exists(select 1 from public.fingerprint_template_mappings m where m.student_id=attendance_corrections.student_id and m.active));

create or replace function public.device_submit_fingerprint_attendance(
  p_device_id text,
  p_template_id smallint,
  p_event_id uuid
) returns jsonb
language plpgsql
security invoker
set search_path = ''
as $$
declare
  mapping public.fingerprint_template_mappings%rowtype;
  student public.students%rowtype;
  lesson public.lessons%rowtype;
  occurrence public.lesson_occurrences%rowtype;
  existing_attendance public.attendance%rowtype;
  inserted_attendance public.attendance%rowtype;
  local_now timestamp without time zone;
  local_date date;
  local_time time without time zone;
  local_day text;
  device_class text;
  occurrence_key text;
  previous_occurrence_id text;
  previous_status text := 'UNKNOWN';
  access_review boolean := false;
  event_key text;
  match_count integer;
  claimed_event text;
  response jsonb;
begin
  if p_device_id is null or p_device_id = '' or p_template_id is null or p_template_id not between 1 and 127 or p_event_id is null then
    raise exception 'Invalid device attendance request' using errcode='22023';
  end if;

  -- The attendance table's unique key is the final duplicate barrier.
  select class_id into device_class from public.registered_devices
    where device_id=p_device_id and auth_user_id=(select auth.uid())
      and active and revoked_at is null and class_id is not null;
  if not found then raise exception 'Device is inactive or not provisioned' using errcode='42501'; end if;
  event_key := p_device_id || ':' || p_event_id::text;

  insert into public.device_scan_events(event_id,device_id,card_uid,template_id,result)
    values(event_key,p_device_id,'FP:'||p_template_id,p_template_id,'PROCESSING')
    on conflict(event_id) do nothing returning event_id into claimed_event;
  if claimed_event is null then
    select response_payload into response from public.device_scan_events
      where device_id=p_device_id and event_id=event_key;
    if found and response is not null then return response; end if;
    return jsonb_build_object('result','UNAVAILABLE','message_key','EVENT_RETRY_IN_PROGRESS');
  end if;

  select * into mapping from public.fingerprint_template_mappings
    where device_id=p_device_id and template_id=p_template_id and active and revoked_at is null;
  if not found then
    response := jsonb_build_object('result','REJECTED','previous_status','UNKNOWN','message_key','UNKNOWN_TEMPLATE');
    update public.device_scan_events set result='REJECTED',response_payload=response
      where event_id=event_key and device_id=p_device_id;
    return response;
  end if;

  select * into student from public.students
    where student_id=mapping.student_id and class_id=device_class and status='Actif';
  if not found then
    response := jsonb_build_object('result','REJECTED','previous_status','UNKNOWN','message_key','INACTIVE_OR_OUT_OF_SCOPE_STUDENT');
    update public.device_scan_events set student_id=mapping.student_id,result='REJECTED',response_payload=response
      where event_id=event_key and device_id=p_device_id;
    return response;
  end if;

  local_now := timezone('Africa/Casablanca',pg_catalog.clock_timestamp());
  local_date := local_now::date;
  local_time := local_now::time;
  local_day := case extract(isodow from local_date)::integer
    when 1 then 'Lundi' when 2 then 'Mardi' when 3 then 'Mercredi'
    when 4 then 'Jeudi' when 5 then 'Vendredi' when 6 then 'Samedi' else 'Dimanche' end;
  select count(*) into match_count from public.lessons l
    where l.class_id=device_class and l.is_active and l.day=local_day
      and l.start_time::time <= local_time and local_time < l.end_time::time;
  if match_count <> 1 then
    response := jsonb_build_object('result','REJECTED','previous_status','UNKNOWN',
      'message_key',case when match_count=0 then 'NO_ACTIVE_LESSON' else 'AMBIGUOUS_ACTIVE_LESSON' end);
    update public.device_scan_events set student_id=student.student_id,result='REJECTED',response_payload=response
      where event_id=event_key and device_id=p_device_id;
    return response;
  end if;
  select * into lesson from public.lessons l
    where l.class_id=device_class and l.is_active and l.day=local_day
      and l.start_time::time <= local_time and local_time < l.end_time::time;

  occurrence_key := lesson.lesson_id || '::' || local_date::text;
  insert into public.lesson_occurrences(occurrence_id,lesson_id,lesson_date,starts_at,ends_at)
    values(occurrence_key,lesson.lesson_id,local_date,
      (local_date+lesson.start_time::time) at time zone 'Africa/Casablanca',
      (local_date+lesson.end_time::time) at time zone 'Africa/Casablanca')
    on conflict(lesson_id,lesson_date) do nothing;
  select * into occurrence from public.lesson_occurrences
    where lesson_id=lesson.lesson_id and lesson_date=local_date;

  select * into existing_attendance from public.attendance
    where occurrence_id=occurrence.occurrence_id and student_id=student.student_id;
  if found then
    response := jsonb_build_object('result','ALREADY_RECORDED','attendance_id',existing_attendance.attendance_id,
      'previous_status','UNKNOWN','message_key','ALREADY_RECORDED');
    update public.device_scan_events set student_id=student.student_id,occurrence_id=occurrence.occurrence_id,
      attendance_id=existing_attendance.attendance_id,result='ALREADY_RECORDED',response_payload=response
      where event_id=event_key and device_id=p_device_id;
    return response;
  end if;

  -- Use the latest completed occurrence in the same class; an unrecorded
  -- occurrence stays UNKNOWN instead of falling through to an older absence.
  select o.occurrence_id into previous_occurrence_id
    from public.lesson_occurrences o join public.lessons l on l.lesson_id=o.lesson_id
    where l.class_id=device_class and l.is_active and o.ends_at<=occurrence.starts_at
    order by o.ends_at desc limit 1;
  if found then
    select coalesce((select c.corrected_status from public.attendance_corrections c
      where c.attendance_id=a.attendance_id order by c.corrected_at desc limit 1),a.status)
      into previous_status from public.attendance a
      where a.occurrence_id=previous_occurrence_id and a.student_id=student.student_id;
    if not found then previous_status := 'UNKNOWN'; end if;
  end if;
  if previous_status not in ('ABSENT','PRESENT') then previous_status := 'UNKNOWN'; end if;
  select exists(select 1 from public.entry_holds h where h.student_id=student.student_id and h.status='ACTIVE')
    into access_review;
  access_review := access_review or previous_status='ABSENT';

  insert into public.attendance(attendance_id,occurrence_id,lesson_id,lesson_date,day,slot_code,class_id,
    student_id,massar_id,student_name,teacher_id,teacher_name,subject_name,status,access_status,recorded_at,provenance)
    values('ATT-'||gen_random_uuid()::text,occurrence.occurrence_id,lesson.lesson_id,local_date,lesson.day,
      lesson.slot_code,lesson.class_id,student.student_id,student.massar_id,student.full_name,
      lesson.teacher_id,lesson.teacher_name,lesson.subject_name,'PRESENT',
      case when access_review then 'ENREGISTRE_A_REVOIR_DIRECTION' else 'AUTORISE' end,
      pg_catalog.clock_timestamp(),'DEVICE_SUPABASE')
    on conflict(occurrence_id,student_id) do nothing returning * into inserted_attendance;

  if not found then
    select * into existing_attendance from public.attendance
      where occurrence_id=occurrence.occurrence_id and student_id=student.student_id;
    response := jsonb_build_object('result','ALREADY_RECORDED','attendance_id',existing_attendance.attendance_id,
      'previous_status',previous_status,'message_key','ALREADY_RECORDED');
    update public.device_scan_events set student_id=student.student_id,occurrence_id=occurrence.occurrence_id,
      attendance_id=existing_attendance.attendance_id,result='ALREADY_RECORDED',response_payload=response
      where event_id=event_key and device_id=p_device_id;
    return response;
  end if;

  response := jsonb_build_object('result','CONFIRMED','attendance_id',inserted_attendance.attendance_id,
    'occurrence_id',occurrence.occurrence_id,'previous_status',previous_status,
    'access_review',access_review,'message_key',case when access_review then 'CONFIRMED_REVIEW' else 'CONFIRMED' end,
    'server_time',pg_catalog.clock_timestamp());
  update public.device_scan_events set student_id=student.student_id,occurrence_id=occurrence.occurrence_id,
    attendance_id=inserted_attendance.attendance_id,previous_session_status=previous_status,
    result='CONFIRMED',response_payload=response where event_id=event_key and device_id=p_device_id;
  return response;
end;
$$;

revoke all on function public.device_submit_fingerprint_attendance(text,smallint,uuid) from public, anon, authenticated;
grant execute on function public.device_submit_fingerprint_attendance(text,smallint,uuid) to authenticated;
