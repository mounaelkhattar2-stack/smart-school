-- Two-student fingerprint pilot: server-side allowlist and slot reconciliation.
--
-- The pilot is limited to two named stable student IDs in TEST-CLASS-01. Until this
-- migration the only restriction was "active student in the device class", which
-- would have allowed any of the other TEST-CLASS-01 students to be enrolled. A frontend
-- check is not a control: the device and the dashboard both call the service
-- RPCs directly, so the allowlist is enforced here.
--
-- The allowlist table starts EMPTY on purpose. No stable student ID is invented
-- from a display name, a local SQLite row, or a class position; an operator must
-- insert the two confirmed IDs. While the table is empty every enrollment is
-- refused, which is the correct fail-closed state.
--
-- This migration also adds SLOT_MAPPING_MISMATCH. The AS608 occupancy bitmap and
-- the server mapping list are two independent sources of truth. When they
-- disagree the terminal must not write: either an orphan template already
-- occupies a slot, or the server believes a template exists that the sensor does
-- not hold. Both need an operator decision, so the code opens a review.

-- 1. Pilot allowlist ---------------------------------------------------------

create table if not exists public.fingerprint_pilot_students (
  student_id text primary key references public.students(student_id) on delete restrict,
  max_templates smallint not null default 5 check (max_templates between 1 and 5),
  enabled boolean not null default true,
  note text check (note is null or pg_catalog.length(note) between 1 and 200),
  created_at timestamptz not null default pg_catalog.clock_timestamp(),
  revoked_at timestamptz,
  constraint fingerprint_pilot_revoked_consistent check (
    revoked_at is null or enabled = false
  )
);
create index if not exists fingerprint_pilot_students_active_idx
  on public.fingerprint_pilot_students(student_id)
  where enabled and revoked_at is null;

alter table public.fingerprint_pilot_students enable row level security;
revoke all on public.fingerprint_pilot_students from public, anon, authenticated;
grant select on public.fingerprint_pilot_students to service_role;

-- Returns 0 for any student outside the pilot. A zero limit means "nothing may
-- be mapped", which is what both the trigger and the RPCs use as their cap.
create or replace function public.pilot_template_limit(p_student_id text)
returns smallint
language sql stable security invoker set search_path = '' as $$
  select coalesce((
    select ps.max_templates from public.fingerprint_pilot_students ps
    where ps.student_id = p_student_id and ps.enabled and ps.revoked_at is null
  ), 0::smallint);
$$;

-- 2. New failure code -------------------------------------------------------

alter table public.fingerprint_enrollment_requests
  drop constraint if exists fingerprint_enrollment_requests_failure_code_check;
alter table public.fingerprint_enrollment_requests
  add constraint fingerprint_enrollment_requests_failure_code_check check (failure_code in (
    'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
    'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN',
    'STUDENT_UNAVAILABLE','MAPPING_CONFLICT','MAX_TEMPLATES_REACHED',
    'SLOT_MAPPING_MISMATCH','STUDENT_NOT_ALLOWED'
  ));
alter table public.fingerprint_enrollment_reviews
  drop constraint if exists fingerprint_enrollment_reviews_failure_code_check;
alter table public.fingerprint_enrollment_reviews
  add constraint fingerprint_enrollment_reviews_failure_code_check check (failure_code in (
    'TEMPLATE_STATE_UNCERTAIN','MAPPING_CONFLICT','STUDENT_UNAVAILABLE',
    'SLOT_MAPPING_MISMATCH'
  ));

-- 3. Per-student template cap ----------------------------------------------

create or replace function public.enforce_fingerprint_template_limit()
returns trigger language plpgsql security invoker set search_path = '' as $$
declare
  template_limit smallint;
  active_count integer;
  excluded_device text := null;
  excluded_template smallint := null;
begin
  -- Only a row that ends up active can raise the count. Revoking or deactivating
  -- a mapping must always succeed, including for a student who left the pilot.
  if not (new.active and new.revoked_at is null) then return new; end if;
  -- Editing an already-active row of the same student cannot raise the count.
  if tg_op = 'UPDATE' and old.active and old.revoked_at is null
     and old.student_id = new.student_id then
    return new;
  end if;
  if tg_op = 'UPDATE' then
    excluded_device := old.device_id;
    excluded_template := old.template_id;
  end if;
  perform pg_catalog.pg_advisory_xact_lock(1935897196,2);
  template_limit := public.pilot_template_limit(new.student_id);
  if template_limit <= 0 then
    raise exception 'Student is not part of the fingerprint pilot' using errcode='23514';
  end if;
  select count(*) into active_count from public.fingerprint_template_mappings m
    where m.student_id = new.student_id and m.active and m.revoked_at is null
      and (m.device_id,m.template_id) is distinct from (excluded_device,excluded_template);
  if active_count >= template_limit then
    raise exception 'A student cannot have more than % active fingerprint templates', template_limit
      using errcode='23514';
  end if;
  return new;
end;
$$;
drop trigger if exists fingerprint_template_student_limit on public.fingerprint_template_mappings;
create trigger fingerprint_template_student_limit
before insert or update on public.fingerprint_template_mappings
for each row execute function public.enforce_fingerprint_template_limit();

-- 4. Review writer accepts the reconciliation code --------------------------

create or replace function public.service_open_fingerprint_enrollment_review(
  p_device_id text, p_request_id uuid, p_template_id smallint, p_failure_code text
) returns void
language plpgsql security invoker set search_path = '' as $$
declare
  request_row public.fingerprint_enrollment_requests%rowtype;
begin
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id;
  if not found or request_row.device_id<>p_device_id then return; end if;
  if p_failure_code is null or p_failure_code not in (
      'TEMPLATE_STATE_UNCERTAIN','MAPPING_CONFLICT','STUDENT_UNAVAILABLE','SLOT_MAPPING_MISMATCH') then
    return;
  end if;
  if p_template_id is not null and p_template_id not between 1 and 127 then return; end if;
  if exists(select 1 from public.fingerprint_enrollment_reviews rv
      where rv.request_id=p_request_id and rv.status='OPEN') then
    return;
  end if;
  insert into public.fingerprint_enrollment_reviews(
    device_id,student_id,request_id,template_id,failure_code,status,opened_at
  ) values (
    p_device_id,request_row.student_id,p_request_id,p_template_id,p_failure_code,'OPEN',
    pg_catalog.clock_timestamp()
  );
end;
$$;

-- 5. Direction recovery: report the pilot state ----------------------------

create or replace function public.service_get_latest_fingerprint_enrollment(
  p_requesting_user_id uuid, p_device_id text, p_student_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  mapping public.fingerprint_template_mappings%rowtype;
  review_row public.fingerprint_enrollment_reviews%rowtype;
  active_template_count integer := 0;
  template_limit smallint := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_requesting_user_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_student_id is null
     or pg_catalog.length(p_student_id) not between 1 and 100 then
    raise exception 'Invalid enrollment lookup' using errcode='22023';
  end if;
  select * into actor from public.profiles
    where id=p_requesting_user_id and role='DIRECTION' and status='ACTIVE';
  if not found then raise exception 'Direction authorization required' using errcode='42501'; end if;
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.active and d.revoked_at is null;
  if not found then raise exception 'Device is not registered' using errcode='22023'; end if;

  template_limit := public.pilot_template_limit(p_student_id);
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=p_student_id and m.active and m.revoked_at is null;
  select * into review_row from public.fingerprint_enrollment_reviews rv
    where rv.device_id=p_device_id and rv.student_id=p_student_id and rv.status='OPEN'
    order by rv.opened_at desc,rv.review_id desc limit 1;
  if found then
    return pg_catalog.jsonb_strip_nulls(pg_catalog.jsonb_build_object(
      'result','OK','status','FAILED','device_id',p_device_id,'student_id',p_student_id,
      'request_id',review_row.request_id,'template_id',review_row.template_id,
      'failure_code',review_row.failure_code,'review_id',review_row.review_id,
      'review_status','OPEN','review_opened_at',review_row.opened_at,'review_required',true,
      'pilot_allowed',template_limit>0,
      'template_count',active_template_count,'max_templates',template_limit,
      'templates_remaining',greatest(template_limit-active_template_count,0)));
  end if;

  update public.fingerprint_enrollment_requests r set status='EXPIRED'
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED')
      and r.expires_at<=now_at;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.student_id=p_student_id
    order by r.created_at desc,r.request_id desc limit 1;
  if found then
    select * into review_row from public.fingerprint_enrollment_reviews rv
      where rv.request_id=request_row.request_id
      order by rv.opened_at desc,rv.review_id desc limit 1;
    return pg_catalog.jsonb_strip_nulls(pg_catalog.jsonb_build_object(
      'result','OK','request_id',request_row.request_id,'status',request_row.status,
      'device_id',request_row.device_id,'student_id',request_row.student_id,
      'template_id',request_row.template_id,'failure_code',request_row.failure_code,
      'completed_at',request_row.completed_at,'created_at',request_row.created_at,
      'expires_at',request_row.expires_at,'review_id',review_row.review_id,
      'review_status',review_row.status,'review_resolution',review_row.resolution,
      'review_opened_at',review_row.opened_at,'review_required',review_row.status='OPEN',
      'pilot_allowed',template_limit>0,
      'template_count',active_template_count,'max_templates',template_limit,
      'templates_remaining',greatest(template_limit-active_template_count,0)));
  end if;

  if active_template_count>0 then
    select * into mapping from public.fingerprint_template_mappings m
      where m.student_id=p_student_id and m.active and m.revoked_at is null
      order by m.created_at desc,m.device_id,m.template_id limit 1;
    return pg_catalog.jsonb_build_object('result','OK','status','COMPLETED',
      'device_id',mapping.device_id,'student_id',p_student_id,'template_id',mapping.template_id,
      'completed_at',mapping.created_at,'pilot_allowed',template_limit>0,
      'template_count',active_template_count,'max_templates',template_limit,
      'templates_remaining',greatest(template_limit-active_template_count,0));
  end if;
  return pg_catalog.jsonb_build_object('result','NONE','device_id',p_device_id,
    'student_id',p_student_id,'pilot_allowed',template_limit>0,
    'template_count',0,'max_templates',template_limit,
    'templates_remaining',template_limit);
end;
$$;

-- 6. Direction start: allowlist and per-student cap -------------------------

create or replace function public.service_start_fingerprint_enrollment(
  p_requesting_user_id uuid, p_device_id text, p_student_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  device public.registered_devices%rowtype;
  student public.students%rowtype;
  pilot public.fingerprint_pilot_students%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  review_code text;
  active_template_count integer := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_requesting_user_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_student_id is null
     or pg_catalog.length(p_student_id) not between 1 and 100 then
    raise exception 'Invalid enrollment request' using errcode='22023';
  end if;
  select * into actor from public.profiles
    where id=p_requesting_user_id and role='DIRECTION' and status='ACTIVE';
  if not found then raise exception 'Direction authorization required' using errcode='42501'; end if;

  -- Keep this lock order aligned with the device configuration trigger.
  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.active and d.revoked_at is null
      and d.auth_user_id is not null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=device.auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  select * into student from public.students s
    where s.student_id=p_student_id and s.class_id=device.class_id and s.status='Actif' for share;
  if not found then raise exception 'Student is inactive or outside the device class' using errcode='22023'; end if;

  -- Only the two pilot students may be enrolled. An empty allowlist refuses
  -- every request, which is the intended state until an operator confirms the
  -- two stable IDs.
  select * into pilot from public.fingerprint_pilot_students ps
    where ps.student_id=p_student_id and ps.enabled and ps.revoked_at is null for share;
  if not found then
    return pg_catalog.jsonb_build_object('result','STUDENT_NOT_ALLOWED',
      'failure_code','STUDENT_NOT_ALLOWED','device_id',p_device_id,'student_id',p_student_id);
  end if;

  -- A review open on this terminal means the sensor may hold an unmapped
  -- template. Nothing may be enrolled until Direction resolves it.
  select rv.failure_code into review_code from public.fingerprint_enrollment_reviews rv
    where rv.device_id=p_device_id and rv.status='OPEN'
    order by rv.opened_at, rv.review_id limit 1;
  if found then
    return pg_catalog.jsonb_build_object('result','REVIEW_REQUIRED','failure_code',review_code,
      'device_id',p_device_id,'student_id',p_student_id);
  end if;

  select count(*) into active_template_count
    from public.fingerprint_template_mappings m
    where m.student_id=p_student_id and m.active and m.revoked_at is null;
  if active_template_count >= pilot.max_templates then
    return pg_catalog.jsonb_build_object('result','MAX_TEMPLATES_REACHED',
      'failure_code','MAX_TEMPLATES_REACHED','device_id',p_device_id,
      'student_id',p_student_id,'template_count',active_template_count,
      'max_templates',pilot.max_templates);
  end if;
  -- Legacy safety net: an uncertain failure that never produced a review row
  -- still blocks a retry for the same student.
  if exists(select 1 from public.fingerprint_enrollment_requests r
      where r.device_id=p_device_id and r.student_id=p_student_id
        and r.status='FAILED' and r.failure_code in ('TEMPLATE_STATE_UNCERTAIN','SLOT_MAPPING_MISMATCH')
        and not exists(select 1 from public.fingerprint_enrollment_reviews rv
          where rv.request_id=r.request_id and rv.status='RESOLVED')) then
    return pg_catalog.jsonb_build_object('result','REVIEW_REQUIRED','failure_code','TEMPLATE_STATE_UNCERTAIN');
  end if;

  update public.fingerprint_enrollment_requests r set status='EXPIRED'
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED') and r.expires_at<=now_at;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED') for update;
  if found then
    if request_row.requested_by=p_requesting_user_id and request_row.student_id=p_student_id then
      return pg_catalog.jsonb_build_object('result','QUEUED','request_id',request_row.request_id,
        'status',request_row.status,'device_id',request_row.device_id,'student_id',request_row.student_id,
        'created_at',request_row.created_at,'expires_at',request_row.expires_at);
    end if;
    return pg_catalog.jsonb_build_object('result','DEVICE_BUSY');
  end if;

  insert into public.fingerprint_enrollment_requests(
    device_id,student_id,requested_by,status,created_at,expires_at
  ) values (p_device_id,p_student_id,p_requesting_user_id,'PENDING',now_at,now_at+interval '10 minutes')
  returning * into request_row;
  return pg_catalog.jsonb_build_object('result','QUEUED','request_id',request_row.request_id,
    'status',request_row.status,'device_id',request_row.device_id,'student_id',request_row.student_id,
    'created_at',request_row.created_at,'expires_at',request_row.expires_at);
end;
$$;

-- 7. Device claim: never hand out work for a non-pilot student --------------

create or replace function public.service_claim_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  review_code text;
  template_limit smallint := 0;
  active_template_count integer := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' then
    raise exception 'Invalid device enrollment claim' using errcode='22023';
  end if;
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;

  -- An unresolved review keeps the sensor off-limits: the device must not take
  -- new work while it may still hold an unmapped template.
  select rv.failure_code into review_code from public.fingerprint_enrollment_reviews rv
    where rv.device_id=p_device_id and rv.status='OPEN'
    order by rv.opened_at, rv.review_id limit 1;
  if found then
    return pg_catalog.jsonb_build_object('result','REVIEW_REQUIRED','failure_code',review_code);
  end if;

  update public.fingerprint_enrollment_requests r set status='EXPIRED'
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED') and r.expires_at<=now_at;

  -- A retried claim returns the same UUID after a lost response. No identity
  -- fields are ever returned to the device.
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status='CLAIMED' for update;
  if found then
    template_limit := public.pilot_template_limit(request_row.student_id);
    if template_limit <= 0 then
      -- The claim may already have reached the sensor, so a human must look at
      -- the terminal before it is reused.
      update public.fingerprint_enrollment_requests set status='FAILED',failure_code='STUDENT_NOT_ALLOWED'
        where request_id=request_row.request_id returning * into request_row;
      perform public.service_open_fingerprint_enrollment_review(
        p_device_id,request_row.request_id,null,'STUDENT_UNAVAILABLE');
      return pg_catalog.jsonb_build_object('result','REVIEW_REQUIRED','failure_code','STUDENT_UNAVAILABLE');
    end if;
    -- A device that lost its local state (or is about to touch the sensor)
    -- re-claims the same request. Extend the window so the capture that follows
    -- cannot finish after expiry and strand an unmapped template on the sensor.
    update public.fingerprint_enrollment_requests set expires_at=now_at+interval '30 minutes'
      where request_id=request_row.request_id returning * into request_row;
    select count(*) into active_template_count from public.fingerprint_template_mappings m
      where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
    return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id,
      'template_count',active_template_count,'max_templates',template_limit,
      'allow_duplicate',active_template_count>=1 and active_template_count<template_limit);
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status='PENDING'
    order by r.created_at,r.request_id for update skip locked limit 1;
  if not found then return pg_catalog.jsonb_build_object('result','NONE'); end if;
  template_limit := public.pilot_template_limit(request_row.student_id);
  if template_limit <= 0 then
    -- Nothing reached the sensor yet, so no review is needed: close the request
    -- and let the terminal go idle.
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='STUDENT_NOT_ALLOWED'
      where request_id=request_row.request_id;
    return pg_catalog.jsonb_build_object('result','NONE');
  end if;
  update public.fingerprint_enrollment_requests set status='CLAIMED',
    claimed_at=now_at,expires_at=now_at+interval '30 minutes'
    where request_id=request_row.request_id returning * into request_row;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id,
    'template_count',active_template_count,'max_templates',template_limit,
    'allow_duplicate',active_template_count>=1 and active_template_count<template_limit);
end;
$$;

-- 8. Duplicate authorization: pilot membership is part of the answer --------

create or replace function public.service_check_fingerprint_enrollment_duplicate(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_template_id smallint
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  mapping public.fingerprint_template_mappings%rowtype;
  template_limit smallint := 0;
  active_template_count integer := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_request_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_template_id is null
     or p_template_id not between 1 and 127 then
    raise exception 'Invalid duplicate check' using errcode='22023';
  end if;
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id and r.device_id=p_device_id for share;
  if not found or request_row.status<>'CLAIMED' or request_row.expires_at<=now_at then
    return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED');
  end if;
  template_limit := public.pilot_template_limit(request_row.student_id);
  if template_limit <= 0 then
    return pg_catalog.jsonb_build_object('result','STUDENT_NOT_ALLOWED');
  end if;
  select * into mapping from public.fingerprint_template_mappings m
    where m.device_id=p_device_id and m.template_id=p_template_id
      and m.active and m.revoked_at is null for share;
  if not found or mapping.student_id is distinct from request_row.student_id then
    return pg_catalog.jsonb_build_object('result','FINGERPRINT_EXISTS');
  end if;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  if active_template_count < 1 or active_template_count >= template_limit then
    return pg_catalog.jsonb_build_object('result','MAX_TEMPLATES_REACHED',
      'failure_code','MAX_TEMPLATES_REACHED','request_id',p_request_id,
      'template_id',p_template_id,'template_count',active_template_count,
      'max_templates',template_limit);
  end if;
  return pg_catalog.jsonb_build_object('result','ALLOW_DUPLICATE',
    'request_id',p_request_id,'template_id',p_template_id,
    'template_count',active_template_count,'max_templates',template_limit);
end;
$$;

-- 9. Completion: allowlist is rechecked before a mapping is written ---------

create or replace function public.service_complete_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_template_id smallint
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  student public.students%rowtype;
  template_limit smallint := 0;
  active_template_count integer := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_request_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_template_id is null
     or p_template_id not between 1 and 127 then
    raise exception 'Invalid enrollment completion' using errcode='22023';
  end if;
  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id and r.device_id=p_device_id for update;
  if not found then raise exception 'Enrollment request not found' using errcode='P0002'; end if;
  if request_row.status='COMPLETED' then
    if request_row.template_id=p_template_id then
      return pg_catalog.jsonb_build_object('result','ENROLLED','request_id',p_request_id,'template_id',p_template_id);
    end if;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'TEMPLATE_STATE_UNCERTAIN');
    return pg_catalog.jsonb_build_object('result','REQUEST_CONFLICT','request_id',p_request_id,
      'failure_code','TEMPLATE_STATE_UNCERTAIN');
  end if;
  if request_row.status='FAILED' and request_row.failure_code='MAPPING_CONFLICT' then
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT');
  end if;
  -- The template is already stored on the sensor at this point. If the request
  -- is no longer claimable, the slot is an orphan and needs operator review.
  if request_row.status<>'CLAIMED' then
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'TEMPLATE_STATE_UNCERTAIN');
    return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED','request_id',p_request_id,
      'failure_code','TEMPLATE_STATE_UNCERTAIN');
  end if;
  if request_row.expires_at<=now_at then
    update public.fingerprint_enrollment_requests set status='EXPIRED'
      where request_id=p_request_id;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'TEMPLATE_STATE_UNCERTAIN');
    return pg_catalog.jsonb_build_object('result','REQUEST_EXPIRED','request_id',p_request_id,
      'failure_code','TEMPLATE_STATE_UNCERTAIN');
  end if;
  select * into student from public.students s
    where s.student_id=request_row.student_id and s.class_id=device.class_id
      and s.status='Actif' for share;
  if not found then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='STUDENT_UNAVAILABLE'
      where request_id=p_request_id;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'STUDENT_UNAVAILABLE');
    return pg_catalog.jsonb_build_object('result','STUDENT_UNAVAILABLE','request_id',p_request_id,
      'failure_code','STUDENT_UNAVAILABLE');
  end if;

  template_limit := public.pilot_template_limit(request_row.student_id);
  if template_limit <= 0 then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='STUDENT_NOT_ALLOWED'
      where request_id=p_request_id;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'STUDENT_UNAVAILABLE');
    return pg_catalog.jsonb_build_object('result','STUDENT_NOT_ALLOWED','request_id',p_request_id,
      'failure_code','STUDENT_NOT_ALLOWED');
  end if;

  -- Any preexisting slot row, including a revoked row, remains reserved. The
  -- student may have up to the pilot limit of active templates.
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  if active_template_count >= template_limit then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAX_TEMPLATES_REACHED'
      where request_id=p_request_id returning * into request_row;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'MAPPING_CONFLICT');
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAX_TEMPLATES_REACHED','template_count',active_template_count,
      'max_templates',template_limit);
  end if;
  if exists(select 1 from public.fingerprint_template_mappings m
      where m.device_id=p_device_id and m.template_id=p_template_id) then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAPPING_CONFLICT'
      where request_id=p_request_id returning * into request_row;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'MAPPING_CONFLICT');
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT','template_count',active_template_count,
      'max_templates',template_limit);
  end if;

  begin
    insert into public.fingerprint_template_mappings(
      device_id,template_id,student_id,active,created_at,revoked_at,enrollment_request_id
    ) values (p_device_id,p_template_id,request_row.student_id,true,now_at,null,p_request_id);
  exception when unique_violation then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAPPING_CONFLICT'
      where request_id=p_request_id returning * into request_row;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'MAPPING_CONFLICT');
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT','template_count',active_template_count,
      'max_templates',template_limit);
  end;

  update public.fingerprint_enrollment_requests set status='COMPLETED',
    template_id=p_template_id,completed_at=now_at
    where request_id=p_request_id returning * into request_row;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  return pg_catalog.jsonb_build_object('result','ENROLLED','request_id',p_request_id,
    'template_id',request_row.template_id,'template_count',active_template_count,
    'max_templates',template_limit,
    'templates_remaining',greatest(template_limit-active_template_count,0));
end;
$$;

-- 10. Failure reporting: reconciliation opens a review ----------------------

create or replace function public.service_fail_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_failure_code text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  review_row public.fingerprint_enrollment_reviews%rowtype;
  reviewable boolean := false;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_request_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_failure_code is null or p_failure_code not in (
       'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
       'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN',
       'SLOT_MAPPING_MISMATCH','MAX_TEMPLATES_REACHED') then
    raise exception 'Invalid enrollment failure' using errcode='22023';
  end if;
  reviewable := p_failure_code in ('TEMPLATE_STATE_UNCERTAIN','SLOT_MAPPING_MISMATCH');
  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id and r.device_id=p_device_id for update;
  if not found then raise exception 'Enrollment request not found' using errcode='P0002'; end if;

  if reviewable then
    -- The terminal has no trustworthy slot number, but the sensor state is not
    -- known to be clean. A claimed request, including one that expired or
    -- closed after claim, therefore needs a durable review with template_id
    -- NULL. Keep an existing review (open or resolved) as the idempotency
    -- receipt.
    select * into review_row from public.fingerprint_enrollment_reviews rv
      where rv.request_id=p_request_id
      order by rv.opened_at desc,rv.review_id desc limit 1;
    if found then
      return pg_catalog.jsonb_build_object(
        'result',case when review_row.status='OPEN' then 'REVIEW_REQUIRED' else 'REVIEW_RESOLVED' end,
        'request_id',p_request_id,'review_id',review_row.review_id,
        'failure_code',review_row.failure_code,'template_id',review_row.template_id,
        'review_status',review_row.status,'request_status',request_row.status);
    end if;
    -- A matching completion already has an authoritative slot. Do not create
    -- a null-slot review that would conflict with the existing mapping. This
    -- is idempotent protection for a stale authenticated client receipt.
    if request_row.status='COMPLETED' and request_row.template_id between 1 and 127
       and exists(
         select 1 from public.fingerprint_template_mappings m
          where m.enrollment_request_id=request_row.request_id
            and m.device_id=request_row.device_id
            and m.student_id=request_row.student_id
            and m.template_id=request_row.template_id
            and m.active and m.revoked_at is null
       ) then
      return pg_catalog.jsonb_build_object('result','ALREADY_ENROLLED',
        'request_id',p_request_id,'template_id',request_row.template_id,
        'request_status','COMPLETED');
    end if;
    if request_row.status='CLAIMED' then
      if request_row.expires_at<=now_at then
        update public.fingerprint_enrollment_requests set status='EXPIRED'
          where request_id=p_request_id returning * into request_row;
      else
        update public.fingerprint_enrollment_requests set status='FAILED',
          failure_code=p_failure_code
          where request_id=p_request_id returning * into request_row;
      end if;
    elsif request_row.status='PENDING' then
      update public.fingerprint_enrollment_requests set status='FAILED',
        failure_code=p_failure_code
        where request_id=p_request_id returning * into request_row;
    elsif request_row.status='FAILED' and request_row.failure_code not in (
        'TEMPLATE_STATE_UNCERTAIN','SLOT_MAPPING_MISMATCH') then
      update public.fingerprint_enrollment_requests set failure_code=p_failure_code
        where request_id=p_request_id returning * into request_row;
    end if;
    if request_row.status not in ('FAILED','EXPIRED','COMPLETED') then
      return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED',
        'request_id',p_request_id,'request_status',request_row.status);
    end if;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,null,p_failure_code);
    select * into review_row from public.fingerprint_enrollment_reviews rv
      where rv.request_id=p_request_id and rv.status='OPEN'
      order by rv.opened_at desc,rv.review_id desc limit 1;
    if not found then
      raise exception 'Unable to persist enrollment review' using errcode='P0001';
    end if;
    return pg_catalog.jsonb_build_object('result','REVIEW_REQUIRED',
      'request_id',p_request_id,'review_id',review_row.review_id,
      'failure_code',review_row.failure_code,'template_id',review_row.template_id,
      'review_status',review_row.status,'request_status',request_row.status);
  end if;

  if request_row.status='FAILED' and request_row.failure_code=p_failure_code then
    return pg_catalog.jsonb_build_object('result','FAILED','request_id',p_request_id,
      'failure_code',p_failure_code,'request_status',request_row.status);
  end if;
  if request_row.status='PENDING' then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code=p_failure_code
      where request_id=p_request_id;
    return pg_catalog.jsonb_build_object('result','FAILED','request_id',p_request_id,
      'failure_code',p_failure_code,'request_status','FAILED');
  end if;
  if request_row.status<>'CLAIMED' then
    if request_row.status in ('EXPIRED','FAILED','COMPLETED') then
      return pg_catalog.jsonb_build_object('result','REQUEST_CLOSED','request_id',p_request_id,
        'request_status',request_row.status);
    end if;
    return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED','request_id',p_request_id,
      'request_status',request_row.status);
  end if;
  if request_row.expires_at<=now_at then
    update public.fingerprint_enrollment_requests set status='EXPIRED'
      where request_id=p_request_id;
    return pg_catalog.jsonb_build_object('result','REQUEST_EXPIRED','request_id',p_request_id,
      'request_status','EXPIRED');
  end if;
  update public.fingerprint_enrollment_requests set status='FAILED',failure_code=p_failure_code
    where request_id=p_request_id;
  return pg_catalog.jsonb_build_object('result','FAILED','request_id',p_request_id,
    'failure_code',p_failure_code,'request_status','FAILED');
end;
$$;

-- 11. Resolution: never map outside the pilot -------------------------------

create or replace function public.service_resolve_fingerprint_enrollment_review(
  p_requesting_user_id uuid, p_review_id uuid, p_resolution text, p_notes text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  review_row public.fingerprint_enrollment_reviews%rowtype;
  student public.students%rowtype;
  device public.registered_devices%rowtype;
  template_limit smallint := 0;
  active_template_count integer := 0;
  now_at timestamptz := pg_catalog.clock_timestamp();
  clean_notes text := nullif(pg_catalog.btrim(coalesce(p_notes,'')),'');
begin
  if p_requesting_user_id is null or p_review_id is null
     or p_resolution is null or p_resolution not in ('TEMPLATE_MAPPED','TEMPLATE_REMOVED','SENSOR_VERIFIED_FREE') then
    raise exception 'Invalid review resolution' using errcode='22023';
  end if;
  if clean_notes is not null and pg_catalog.length(clean_notes)>500 then
    raise exception 'Review notes are too long' using errcode='22023';
  end if;
  select * into actor from public.profiles
    where id=p_requesting_user_id and role='DIRECTION' and status='ACTIVE';
  if not found then raise exception 'Direction authorization required' using errcode='42501'; end if;

  perform pg_catalog.pg_advisory_xact_lock(1935897196,1);
  -- Read the review without locking it, then lock the device first. The device
  -- RPCs lock registered_devices before they touch reviews, so this order keeps
  -- a resolve and an in-flight completion from deadlocking each other.
  select * into review_row from public.fingerprint_enrollment_reviews rv
    where rv.review_id=p_review_id;
  if not found then raise exception 'Enrollment review not found' using errcode='P0002'; end if;
  select * into device from public.registered_devices d
    where d.device_id=review_row.device_id and d.active and d.revoked_at is null for update;
  if not found then raise exception 'Device is not registered' using errcode='22023'; end if;
  select * into review_row from public.fingerprint_enrollment_reviews rv
    where rv.review_id=p_review_id for update;
  if not found then raise exception 'Enrollment review not found' using errcode='P0002'; end if;
  if review_row.status='RESOLVED' then
    return pg_catalog.jsonb_build_object('result','ALREADY_RESOLVED','review_id',p_review_id,
      'resolution',review_row.resolution);
  end if;
  -- Manual removal and "verified free" are physical actions that must be
  -- documented; only a mapped template speaks for itself.
  if p_resolution<>'TEMPLATE_MAPPED' and clean_notes is null then
    raise exception 'Notes are required for this resolution' using errcode='22023';
  end if;

  if p_resolution='TEMPLATE_MAPPED' then
    if review_row.template_id is null then
      raise exception 'The review has no template slot to map' using errcode='22023';
    end if;
    select * into student from public.students s
      where s.student_id=review_row.student_id and s.class_id=device.class_id
        and s.status='Actif' for share;
    if not found then raise exception 'Student is inactive or outside the device class' using errcode='22023'; end if;
    template_limit := public.pilot_template_limit(review_row.student_id);
    if template_limit <= 0 then
      raise exception 'Student is not part of the fingerprint pilot' using errcode='22023';
    end if;
    if exists(select 1 from public.fingerprint_template_mappings m
        where m.device_id=review_row.device_id and m.template_id=review_row.template_id) then
      raise exception 'That sensor slot is already mapped' using errcode='22023';
    end if;
    select count(*) into active_template_count from public.fingerprint_template_mappings m
      where m.student_id=review_row.student_id and m.active and m.revoked_at is null;
    if active_template_count >= template_limit then
      raise exception 'Student already has the maximum number of active templates' using errcode='22023';
    end if;
    begin
      insert into public.fingerprint_template_mappings(
        device_id,template_id,student_id,active,created_at,revoked_at,enrollment_request_id
      ) values (review_row.device_id,review_row.template_id,review_row.student_id,true,now_at,null,
        review_row.request_id);
    exception when unique_violation then
      raise exception 'That sensor slot is already mapped' using errcode='22023';
    end;
  end if;

  update public.fingerprint_enrollment_reviews set status='RESOLVED',
    resolved_at=now_at,resolved_by=p_requesting_user_id,resolution=p_resolution,notes=clean_notes
    where review_id=p_review_id returning * into review_row;
  insert into public.audit_log(event_id,actor_user_id,action,entity_type,entity_id,created_at)
    values(gen_random_uuid()::text,p_requesting_user_id,'FINGERPRINT_ENROLLMENT_REVIEW_RESOLVED',
      'fingerprint_enrollment_review',p_review_id::text,now_at);
  return pg_catalog.jsonb_build_object('result','RESOLVED','review_id',p_review_id,
    'resolution',p_resolution,'template_id',review_row.template_id,
    'student_id',review_row.student_id,'resolved_at',review_row.resolved_at);
end;
$$;

-- 12. Grants ----------------------------------------------------------------

revoke all on function public.pilot_template_limit(text) from public,anon,authenticated;
revoke all on function public.enforce_fingerprint_template_limit() from public,anon,authenticated;
revoke all on function public.service_get_latest_fingerprint_enrollment(uuid,text,text) from public,anon,authenticated;
revoke all on function public.service_start_fingerprint_enrollment(uuid,text,text) from public,anon,authenticated;
revoke all on function public.service_claim_fingerprint_enrollment(uuid,text) from public,anon,authenticated;
revoke all on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) from public,anon,authenticated;
revoke all on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) from public,anon,authenticated;
revoke all on function public.service_check_fingerprint_enrollment_duplicate(uuid,text,uuid,smallint) from public,anon,authenticated;
revoke all on function public.service_open_fingerprint_enrollment_review(text,uuid,smallint,text) from public,anon,authenticated;
revoke all on function public.service_resolve_fingerprint_enrollment_review(uuid,uuid,text,text) from public,anon,authenticated;

grant execute on function public.pilot_template_limit(text) to service_role;
grant execute on function public.enforce_fingerprint_template_limit() to service_role;
grant execute on function public.service_get_latest_fingerprint_enrollment(uuid,text,text) to service_role;
grant execute on function public.service_start_fingerprint_enrollment(uuid,text,text) to service_role;
grant execute on function public.service_claim_fingerprint_enrollment(uuid,text) to service_role;
grant execute on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) to service_role;
grant execute on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) to service_role;
grant execute on function public.service_check_fingerprint_enrollment_duplicate(uuid,text,uuid,smallint) to service_role;
grant execute on function public.service_open_fingerprint_enrollment_review(text,uuid,smallint,text) to service_role;
grant execute on function public.service_resolve_fingerprint_enrollment_review(uuid,uuid,text,text) to service_role;
