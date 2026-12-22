-- Server-mediated AS608 enrollment requests. The sensor remains the only place
-- where biometric captures and templates exist. This migration must follow the
-- device-attendance schema migration.

create table if not exists public.fingerprint_enrollment_requests (
  request_id uuid primary key default gen_random_uuid(),
  device_id text not null references public.registered_devices(device_id) on delete restrict,
  student_id text not null references public.students(student_id) on delete restrict,
  requested_by uuid not null references public.profiles(id) on delete restrict,
  status text not null default 'PENDING'
    check (status in ('PENDING','CLAIMED','COMPLETED','FAILED','EXPIRED')),
  template_id smallint check (template_id between 1 and 127),
  failure_code text check (failure_code in (
    'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
    'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN',
    'STUDENT_UNAVAILABLE','MAPPING_CONFLICT'
  )),
  created_at timestamptz not null default pg_catalog.clock_timestamp(),
  expires_at timestamptz not null,
  claimed_at timestamptz,
  completed_at timestamptz,
  constraint fingerprint_enrollment_request_state_valid check (
    (status = 'COMPLETED' and template_id is not null and failure_code is null and completed_at is not null) or
    (status = 'FAILED' and template_id is null and failure_code is not null and completed_at is null) or
    (status in ('PENDING','CLAIMED','EXPIRED') and template_id is null and failure_code is null and completed_at is null)
  ),
  constraint fingerprint_enrollment_request_expiry_valid check (expires_at > created_at)
);

create unique index if not exists fingerprint_enrollment_one_inflight_per_device
  on public.fingerprint_enrollment_requests(device_id)
  where status in ('PENDING','CLAIMED');
create index if not exists fingerprint_enrollment_direction_status_idx
  on public.fingerprint_enrollment_requests(requested_by,created_at desc);

-- This link makes a mapping auditable through the Direction request without
-- storing student names or biometric material in the mapping table.
alter table public.fingerprint_template_mappings
  add column if not exists enrollment_request_id uuid
    references public.fingerprint_enrollment_requests(request_id) on delete restrict;
create unique index if not exists fingerprint_mapping_enrollment_request_unique
  on public.fingerprint_template_mappings(enrollment_request_id)
  where enrollment_request_id is not null;

alter table public.fingerprint_enrollment_requests enable row level security;
revoke all on public.fingerprint_enrollment_requests from public, anon, authenticated;
grant select, insert, update on public.fingerprint_enrollment_requests to service_role;
grant insert on public.fingerprint_template_mappings to service_role;

create or replace function public.service_start_fingerprint_enrollment(
  p_requesting_user_id uuid, p_device_id text, p_student_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  device public.registered_devices%rowtype;
  student public.students%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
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

  if exists(select 1 from public.fingerprint_template_mappings m
      where m.student_id=p_student_id and m.active and m.revoked_at is null) then
    return pg_catalog.jsonb_build_object('result','ALREADY_ENROLLED');
  end if;
  if exists(select 1 from public.fingerprint_enrollment_requests r
      where r.device_id=p_device_id and r.student_id=p_student_id
        and r.status='FAILED' and r.failure_code='TEMPLATE_STATE_UNCERTAIN') then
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

create or replace function public.service_get_fingerprint_enrollment_status(
  p_requesting_user_id uuid, p_request_id uuid
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  actor public.profiles%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_requesting_user_id is null or p_request_id is null then
    raise exception 'Invalid enrollment status request' using errcode='22023';
  end if;
  select * into actor from public.profiles
    where id=p_requesting_user_id and role='DIRECTION' and status='ACTIVE';
  if not found then raise exception 'Direction authorization required' using errcode='42501'; end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id and r.requested_by=p_requesting_user_id for update;
  if not found then raise exception 'Enrollment request not found' using errcode='P0002'; end if;
  if request_row.status in ('PENDING','CLAIMED') and request_row.expires_at<=now_at then
    update public.fingerprint_enrollment_requests set status='EXPIRED'
      where request_id=request_row.request_id returning * into request_row;
  end if;
  return pg_catalog.jsonb_strip_nulls(pg_catalog.jsonb_build_object(
    'result','OK','request_id',request_row.request_id,'status',request_row.status,
    'device_id',request_row.device_id,'student_id',request_row.student_id,
    'template_id',request_row.template_id,'failure_code',request_row.failure_code,
    'completed_at',request_row.completed_at));
end;
$$;

create or replace function public.service_claim_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  student public.students%rowtype;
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
  update public.fingerprint_enrollment_requests r set status='EXPIRED'
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED') and r.expires_at<=now_at;

  -- A retried claim returns the same UUID after a lost response. No identity
  -- fields are ever returned to the device.
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status='CLAIMED' for update;
  if found then
    return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id);
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.status='PENDING'
    order by r.created_at,r.request_id for update skip locked limit 1;
  if not found then return pg_catalog.jsonb_build_object('result','NONE'); end if;
  update public.fingerprint_enrollment_requests set status='CLAIMED',
    claimed_at=now_at,expires_at=now_at+interval '30 minutes'
    where request_id=request_row.request_id returning * into request_row;
  return pg_catalog.jsonb_build_object('result','PENDING','request_id',request_row.request_id);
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
    return pg_catalog.jsonb_build_object('result','REQUEST_CONFLICT','request_id',p_request_id);
  end if;
  if request_row.status='FAILED' and request_row.failure_code='MAPPING_CONFLICT' then
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT');
  end if;
  if request_row.status<>'CLAIMED' then
    return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED','request_id',p_request_id);
  end if;
  if request_row.expires_at<=now_at then
    update public.fingerprint_enrollment_requests set status='EXPIRED'
      where request_id=p_request_id;
    return pg_catalog.jsonb_build_object('result','REQUEST_EXPIRED','request_id',p_request_id);
  end if;
  select * into student from public.students s
    where s.student_id=request_row.student_id and s.class_id=device.class_id
      and s.status='Actif' for share;
  if not found then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='STUDENT_UNAVAILABLE'
      where request_id=p_request_id;
    return pg_catalog.jsonb_build_object('result','STUDENT_UNAVAILABLE','request_id',p_request_id,
      'failure_code','STUDENT_UNAVAILABLE');
  end if;

  -- Any preexisting template row, including a revoked row, is reserved. Any
  -- active student mapping blocks a second template. Never UPDATE or replace it.
  if exists(select 1 from public.fingerprint_template_mappings m
      where m.device_id=p_device_id and m.template_id=p_template_id)
     or exists(select 1 from public.fingerprint_template_mappings m
      where m.student_id=request_row.student_id and m.active and m.revoked_at is null) then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAPPING_CONFLICT'
      where request_id=p_request_id returning * into request_row;
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT');
  end if;

  begin
    insert into public.fingerprint_template_mappings(
      device_id,template_id,student_id,active,created_at,revoked_at,enrollment_request_id
    ) values (p_device_id,p_template_id,request_row.student_id,true,now_at,null,p_request_id);
  exception when unique_violation then
    update public.fingerprint_enrollment_requests set status='FAILED',failure_code='MAPPING_CONFLICT'
      where request_id=p_request_id returning * into request_row;
    return pg_catalog.jsonb_build_object('result','MAPPING_CONFLICT','request_id',p_request_id,
      'failure_code','MAPPING_CONFLICT');
  end;

  update public.fingerprint_enrollment_requests set status='COMPLETED',
    template_id=p_template_id,completed_at=now_at
    where request_id=p_request_id returning * into request_row;
  return pg_catalog.jsonb_build_object('result','ENROLLED','request_id',p_request_id,
    'template_id',request_row.template_id);
end;
$$;

create or replace function public.service_fail_fingerprint_enrollment(
  p_auth_user_id uuid, p_device_id text, p_request_id uuid, p_failure_code text
) returns jsonb
language plpgsql security invoker set search_path = '' as $$
declare
  device public.registered_devices%rowtype;
  request_row public.fingerprint_enrollment_requests%rowtype;
  now_at timestamptz := pg_catalog.clock_timestamp();
begin
  if p_auth_user_id is null or p_request_id is null or p_device_id is null
     or p_device_id !~ '^[A-Za-z0-9_-]{1,64}$' or p_failure_code not in (
       'FINGERPRINT_EXISTS','INVALID_CAPTURE','INCOMPLETE_ENROLLMENT',
       'SENSOR_COMMUNICATION','NO_SLOT_AVAILABLE','TEMPLATE_STATE_UNCERTAIN') then
    raise exception 'Invalid enrollment failure' using errcode='22023';
  end if;
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.auth_user_id=p_auth_user_id
      and d.active and d.revoked_at is null and d.class_id is not null for update;
  if not found or exists(select 1 from public.profiles p where p.id=p_auth_user_id) then
    raise exception 'Device not authorized' using errcode='42501';
  end if;
  select * into request_row from public.fingerprint_enrollment_requests r
    where r.request_id=p_request_id and r.device_id=p_device_id for update;
  if not found then raise exception 'Enrollment request not found' using errcode='P0002'; end if;
  if request_row.status='FAILED' and request_row.failure_code=p_failure_code then
    return pg_catalog.jsonb_build_object('result','FAILED','request_id',p_request_id,
      'failure_code',p_failure_code);
  end if;
  if request_row.status<>'CLAIMED' then
    return pg_catalog.jsonb_build_object('result','REQUEST_NOT_CLAIMED','request_id',p_request_id);
  end if;
  if request_row.expires_at<=now_at then
    update public.fingerprint_enrollment_requests set status='EXPIRED'
      where request_id=p_request_id;
    return pg_catalog.jsonb_build_object('result','REQUEST_EXPIRED','request_id',p_request_id);
  end if;
  update public.fingerprint_enrollment_requests set status='FAILED',failure_code=p_failure_code
    where request_id=p_request_id;
  return pg_catalog.jsonb_build_object('result','FAILED','request_id',p_request_id,
    'failure_code',p_failure_code);
end;
$$;

revoke all on function public.service_start_fingerprint_enrollment(uuid,text,text) from public,anon,authenticated;
revoke all on function public.service_get_fingerprint_enrollment_status(uuid,uuid) from public,anon,authenticated;
revoke all on function public.service_claim_fingerprint_enrollment(uuid,text) from public,anon,authenticated;
revoke all on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) from public,anon,authenticated;
revoke all on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) from public,anon,authenticated;
grant execute on function public.service_start_fingerprint_enrollment(uuid,text,text) to service_role;
grant execute on function public.service_get_fingerprint_enrollment_status(uuid,uuid) to service_role;
grant execute on function public.service_claim_fingerprint_enrollment(uuid,text) to service_role;
grant execute on function public.service_complete_fingerprint_enrollment(uuid,text,uuid,smallint) to service_role;
grant execute on function public.service_fail_fingerprint_enrollment(uuid,text,uuid,text) to service_role;
