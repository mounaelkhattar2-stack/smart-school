-- Operator review lifecycle for AS608 enrollment.
--
-- TEMPLATE_STATE_UNCERTAIN means the sensor may already hold a template that is
-- not mapped to anybody, and MAPPING_CONFLICT means the server refused to map a
-- template the sensor already stored. In both cases the terminal must stop
-- claiming work and Direction must make a documented decision, otherwise the
-- sensor fills with orphan templates or a slot is silently wasted.
--
-- This migration replaces the four write paths from 20261220000300 so that:
--   * a conflict or uncertain outcome opens a durable review row;
--   * an open review blocks the whole terminal, not just one student;
--   * Direction can resolve the review exactly once, with an audit trail.

alter table public.fingerprint_enrollment_requests
  drop constraint if exists fingerprint_enrollment_requests_failure_code_check;
alter table public.fingerprint_enrollment_requests
  add constraint fingerprint_enrollment_requests_failure_code_check check (failure_code in (
    'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
    'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN',
    'STUDENT_UNAVAILABLE','MAPPING_CONFLICT','MAX_TEMPLATES_REACHED'
  ));
alter table public.fingerprint_enrollment_reviews
  drop constraint if exists fingerprint_enrollment_reviews_failure_code_check;
alter table public.fingerprint_enrollment_reviews
  add constraint fingerprint_enrollment_reviews_failure_code_check check (failure_code in (
    'TEMPLATE_STATE_UNCERTAIN','MAPPING_CONFLICT','STUDENT_UNAVAILABLE'
  ));

-- The old index limited a student to one active template. The pilot keeps the
-- stable student ID and permits five unique slots for that student.
drop index if exists public.fingerprint_template_student_active_unique;

create or replace function public.enforce_fingerprint_template_limit()
returns trigger language plpgsql security invoker set search_path = '' as $$
declare
  active_count integer;
  excluded_device text := null;
  excluded_template smallint := null;
begin
  if tg_op='UPDATE' then
    excluded_device := old.device_id;
    excluded_template := old.template_id;
  end if;
  if new.active and new.revoked_at is null then
    perform pg_catalog.pg_advisory_xact_lock(1935897196,2);
    select count(*) into active_count from public.fingerprint_template_mappings m
      where m.student_id=new.student_id and m.active and m.revoked_at is null
        and (m.device_id,m.template_id) is distinct from (excluded_device,excluded_template);
    if active_count >= 5 then
      raise exception 'A student cannot have more than five active fingerprint templates'
        using errcode='23514';
    end if;
  end if;
  return new;
end;
$$;
drop trigger if exists fingerprint_template_student_limit on public.fingerprint_template_mappings;
create trigger fingerprint_template_student_limit
before insert or update on public.fingerprint_template_mappings
for each row execute function public.enforce_fingerprint_template_limit();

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
      'template_count',active_template_count,'max_templates',5,
      'templates_remaining',greatest(5-active_template_count,0)));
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
      'template_count',active_template_count,'max_templates',5,
      'templates_remaining',greatest(5-active_template_count,0)));
  end if;

  if active_template_count>0 then
    select * into mapping from public.fingerprint_template_mappings m
      where m.student_id=p_student_id and m.active and m.revoked_at is null
      order by m.created_at desc,m.device_id,m.template_id limit 1;
    return pg_catalog.jsonb_build_object('result','OK','status','COMPLETED',
      'device_id',mapping.device_id,'student_id',p_student_id,'template_id',mapping.template_id,
      'completed_at',mapping.created_at,'template_count',active_template_count,
      'max_templates',5,'templates_remaining',greatest(5-active_template_count,0));
  end if;
  return pg_catalog.jsonb_build_object('result','NONE','device_id',p_device_id,
    'student_id',p_student_id,'template_count',0,'max_templates',5,'templates_remaining',5);
end;
$$;

create or replace function public.service_start_fingerprint_enrollment(
  p_requesting_user_id uuid, p_device_id text, p_student_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  device public.registered_devices%rowtype;
  student public.students%rowtype;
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
  if active_template_count >= 5 then
    return pg_catalog.jsonb_build_object('result','MAX_TEMPLATES_REACHED',
      'failure_code','MAX_TEMPLATES_REACHED','device_id',p_device_id,
      'student_id',p_student_id,'template_count',active_template_count,'max_templates',5);
  end if;
  -- Legacy safety net: an uncertain failure that never produced a review row
  -- still blocks a retry for the same student.
  if exists(select 1 from public.fingerprint_enrollment_requests r
      where r.device_id=p_device_id and r.student_id=p_student_id
        and r.status='FAILED' and r.failure_code='TEMPLATE_STATE_UNCERTAIN'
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

create or replace function public.service_claim_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  review_code text;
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
    -- A device that lost its local state (or is about to touch the sensor)
    -- re-claims the same request. Extend the window so the capture that follows
    -- cannot finish after expiry and strand an unmapped template on the sensor.
    update public.fingerprint_enrollment_requests set expires_at=now_at+interval '30 minutes'
      where request_id=request_row.request_id returning * into request_row;
    select count(*) into active_template_count from public.fingerprint_template_mappings m
      where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
    return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id,
      'template_count',active_template_count,'max_templates',5,
      'allow_duplicate',active_template_count between 1 and 4);
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status='PENDING'
    order by r.created_at,r.request_id for update skip locked limit 1;
  if not found then return pg_catalog.jsonb_build_object('result','NONE'); end if;
  update public.fingerprint_enrollment_requests set status='CLAIMED',
    claimed_at=now_at,expires_at=now_at+interval '30 minutes'
    where request_id=request_row.request_id returning * into request_row;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id,
    'template_count',active_template_count,'max_templates',5,
    'allow_duplicate',active_template_count between 1 and 4);
end;
$$;

-- An AS608 fast search may find an existing template while enrolling the same
-- finger again. The device asks the server to verify ownership of that exact
-- slot before it may continue the second capture and create a new slot.
create or replace function public.service_check_fingerprint_enrollment_duplicate(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_template_id smallint
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  mapping public.fingerprint_template_mappings%rowtype;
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
  select * into mapping from public.fingerprint_template_mappings m
    where m.device_id=p_device_id and m.template_id=p_template_id
      and m.active and m.revoked_at is null for share;
  if not found or mapping.student_id is distinct from request_row.student_id then
    return pg_catalog.jsonb_build_object('result','FINGERPRINT_EXISTS');
  end if;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  if active_template_count not between 1 and 4 then
    return pg_catalog.jsonb_build_object('result','MAX_TEMPLATES_REACHED',
      'template_count',active_template_count,'max_templates',5);
  end if;
  return pg_catalog.jsonb_build_object('result','ALLOW_DUPLICATE',
    'request_id',p_request_id,'template_id',p_template_id,
    'template_count',active_template_count,'max_templates',5);
end;
$$;

-- Shared helper: open a review exactly once per request. A request that already
-- has an open review keeps the first failure code so the operator sees why the
-- terminal stopped.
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
  if p_failure_code is null or p_failure_code not in ('TEMPLATE_STATE_UNCERTAIN','MAPPING_CONFLICT','STUDENT_UNAVAILABLE') then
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

create or replace function public.service_complete_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_template_id smallint
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  student public.students%rowtype;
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

  -- Any preexisting slot row, including a revoked row, remains reserved. The
  -- student may have up to five active templates across the pilot.
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  if active_template_count >= 5 then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAX_TEMPLATES_REACHED'
      where request_id=p_request_id returning * into request_row;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'MAPPING_CONFLICT');
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAX_TEMPLATES_REACHED','template_count',active_template_count,'max_templates',5);
  end if;
  if exists(select 1 from public.fingerprint_template_mappings m
      where m.device_id=p_device_id and m.template_id=p_template_id) then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAPPING_CONFLICT'
      where request_id=p_request_id returning * into request_row;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,p_template_id,'MAPPING_CONFLICT');
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT','template_count',active_template_count,'max_templates',5);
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
      'failure_code','MAPPING_CONFLICT','template_count',active_template_count,'max_templates',5);
  end;

  update public.fingerprint_enrollment_requests set status='COMPLETED',
    template_id=p_template_id,completed_at=now_at
    where request_id=p_request_id returning * into request_row;
  select count(*) into active_template_count from public.fingerprint_template_mappings m
    where m.student_id=request_row.student_id and m.active and m.revoked_at is null;
  return pg_catalog.jsonb_build_object('result','ENROLLED','request_id',p_request_id,
    'template_id',request_row.template_id,'template_count',active_template_count,
    'max_templates',5,'templates_remaining',greatest(5-active_template_count,0));
end;
$$;

create or replace function public.service_fail_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_failure_code text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  review_row public.fingerprint_enrollment_reviews%rowtype;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_request_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_failure_code is null or p_failure_code not in (
       'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
       'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN') then
    raise exception 'Invalid enrollment failure' using errcode='22023';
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

  if p_failure_code='TEMPLATE_STATE_UNCERTAIN' then
    -- The terminal has no trustworthy slot number, but it may have stored a
    -- template. A claimed request, including one that expired or closed after
    -- claim, therefore needs a durable review with template_id NULL. Keep an
    -- existing review (open or resolved) as the idempotency receipt.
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
          failure_code='TEMPLATE_STATE_UNCERTAIN'
          where request_id=p_request_id returning * into request_row;
      end if;
    elsif request_row.status='PENDING' then
      update public.fingerprint_enrollment_requests set status='FAILED',
        failure_code='TEMPLATE_STATE_UNCERTAIN'
        where request_id=p_request_id returning * into request_row;
    elsif request_row.status='FAILED' and request_row.failure_code<>'TEMPLATE_STATE_UNCERTAIN' then
      update public.fingerprint_enrollment_requests set failure_code='TEMPLATE_STATE_UNCERTAIN'
        where request_id=p_request_id returning * into request_row;
    end if;
    if request_row.status not in ('FAILED','EXPIRED','COMPLETED') then
      return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED',
        'request_id',p_request_id,'request_status',request_row.status);
    end if;
    perform public.service_open_fingerprint_enrollment_review(
      p_device_id,p_request_id,null,'TEMPLATE_STATE_UNCERTAIN');
    select * into review_row from public.fingerprint_enrollment_reviews rv
      where rv.request_id=p_request_id and rv.status='OPEN'
      order by rv.opened_at desc,rv.review_id desc limit 1;
    if not found then
      raise exception 'Unable to persist uncertain enrollment review' using errcode='P0001';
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

-- Direction resolves an open review exactly once. TEMPLATE_MAPPED is the only
-- resolution that creates a mapping, and it reuses the exact template slot the
-- device reported; the other resolutions document that the slot is free again.
create or replace function public.service_resolve_fingerprint_enrollment_review(
  p_requesting_user_id uuid, p_review_id uuid, p_resolution text, p_notes text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  review_row public.fingerprint_enrollment_reviews%rowtype;
  student public.students%rowtype;
  device public.registered_devices%rowtype;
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
    if exists(select 1 from public.fingerprint_template_mappings m
        where m.device_id=review_row.device_id and m.template_id=review_row.template_id) then
      raise exception 'That sensor slot is already mapped' using errcode='22023';
    end if;
    select count(*) into active_template_count from public.fingerprint_template_mappings m
      where m.student_id=review_row.student_id and m.active and m.revoked_at is null;
    if active_template_count >= 5 then
      raise exception 'Student already has five active templates' using errcode='22023';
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

revoke all on function public.service_start_fingerprint_enrollment(uuid,text,text) from public,anon,authenticated;
revoke all on function public.service_claim_fingerprint_enrollment(uuid,text) from public,anon,authenticated;
revoke all on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) from public,anon,authenticated;
revoke all on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) from public,anon,authenticated;
revoke all on function public.service_open_fingerprint_enrollment_review(text,uuid,smallint,text) from public,anon,authenticated;
revoke all on function public.service_check_fingerprint_enrollment_duplicate(uuid,text,uuid,smallint) from public,anon,authenticated;
revoke all on function public.service_resolve_fingerprint_enrollment_review(uuid,uuid,text,text) from public,anon,authenticated;
revoke all on function public.enforce_fingerprint_template_limit() from public,anon,authenticated;
revoke all on function public.service_get_latest_fingerprint_enrollment(uuid,text,text) from public,anon,authenticated;
grant execute on function public.service_start_fingerprint_enrollment(uuid,text,text) to service_role;
grant execute on function public.service_claim_fingerprint_enrollment(uuid,text) to service_role;
grant execute on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) to service_role;
grant execute on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) to service_role;
grant execute on function public.service_open_fingerprint_enrollment_review(text,uuid,smallint,text) to service_role;
grant execute on function public.service_check_fingerprint_enrollment_duplicate(uuid,text,uuid,smallint) to service_role;
grant execute on function public.service_resolve_fingerprint_enrollment_review(uuid,uuid,text,text) to service_role;
grant execute on function public.enforce_fingerprint_template_limit() to service_role;
grant execute on function public.service_get_latest_fingerprint_enrollment(uuid,text,text) to service_role;
