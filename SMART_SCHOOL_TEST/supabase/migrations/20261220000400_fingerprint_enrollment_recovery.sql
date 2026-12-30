-- Direction-side recovery and operator review tracking for AS608 enrollment.
--
-- The device-attendance migration revokes every direct read grant on
-- fingerprint_template_mappings and fingerprint_enrollment_requests, so the
-- dashboard can only learn enrollment state through a server function. The
-- drawer used to remember the request id in sessionStorage, which meant a new
-- machine, a cleared session, or a private window lost sight of an enrollment
-- that still needed an operator decision -- including TEMPLATE_STATE_UNCERTAIN,
-- where the sensor slot may already be occupied.
--
-- A review row is the durable record of that decision. While a review is open,
-- the device cannot claim new work and Direction cannot start a new enrollment,
-- because the sensor may hold a template that is not mapped to anybody.

create table if not exists public.fingerprint_enrollment_reviews (
  review_id uuid primary key default gen_random_uuid(),
  device_id text not null references public.registered_devices(device_id) on delete restrict,
  student_id text not null references public.students(student_id) on delete restrict,
  request_id uuid references public.fingerprint_enrollment_requests(request_id) on delete set null,
  template_id smallint check (template_id between 1 and 127),
  failure_code text not null check (failure_code in ('TEMPLATE_STATE_UNCERTAIN','MAPPING_CONFLICT')),
  status text not null default 'OPEN' check (status in ('OPEN','RESOLVED')),
  opened_at timestamptz not null default pg_catalog.clock_timestamp(),
  resolved_at timestamptz,
  resolved_by uuid references public.profiles(id) on delete restrict,
  resolution text check (resolution in ('TEMPLATE_MAPPED','TEMPLATE_REMOVED','SENSOR_VERIFIED_FREE')),
  notes text check (notes is null or pg_catalog.length(notes) between 1 and 500),
  constraint fingerprint_enrollment_review_state_valid check (
    (status = 'OPEN' and resolved_at is null and resolved_by is null and resolution is null) or
    (status = 'RESOLVED' and resolved_at is not null and resolved_by is not null and resolution is not null)
  )
);
create unique index if not exists fingerprint_enrollment_review_one_open_per_request
  on public.fingerprint_enrollment_reviews(request_id)
  where status = 'OPEN' and request_id is not null;
create index if not exists fingerprint_enrollment_review_open_idx
  on public.fingerprint_enrollment_reviews(device_id, opened_at desc)
  where status = 'OPEN';
create index if not exists fingerprint_enrollment_review_student_idx
  on public.fingerprint_enrollment_reviews(student_id, opened_at desc);

alter table public.fingerprint_enrollment_reviews enable row level security;
revoke all on public.fingerprint_enrollment_reviews from public, anon, authenticated;
grant select, insert, update on public.fingerprint_enrollment_reviews to service_role;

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
  -- Refuse to describe an unknown or retired terminal.
  select * into device from public.registered_devices d
    where d.device_id=p_device_id and d.active and d.revoked_at is null;
  if not found then raise exception 'Device is not registered' using errcode='22023'; end if;

  -- An open review outranks every other state: it means the sensor may already
  -- hold a template that is not mapped, so nothing may be retried yet.
  select * into review_row from public.fingerprint_enrollment_reviews rv
    where rv.device_id=p_device_id and rv.student_id=p_student_id and rv.status='OPEN'
    order by rv.opened_at desc, rv.review_id desc limit 1;
  if found then
    return pg_catalog.jsonb_strip_nulls(pg_catalog.jsonb_build_object(
      'result','OK','status','FAILED','device_id',p_device_id,'student_id',p_student_id,
      'request_id',review_row.request_id,'template_id',review_row.template_id,
      'failure_code',review_row.failure_code,'review_id',review_row.review_id,
      'review_status','OPEN','review_opened_at',review_row.opened_at,
      'review_required',true));
  end if;

  -- An active mapping is the authoritative "already enrolled" answer. Search it
  -- across every device, exactly like service_start_fingerprint_enrollment,
  -- because a student enrolled on another terminal is already enrolled.
  select * into mapping from public.fingerprint_template_mappings m
    where m.student_id=p_student_id and m.active and m.revoked_at is null
    order by m.created_at desc, m.device_id limit 1;
  if found then
    return pg_catalog.jsonb_build_object(
      'result','OK','status','COMPLETED','device_id',mapping.device_id,
      'student_id',mapping.student_id,'template_id',mapping.template_id,
      'completed_at',mapping.created_at);
  end if;

  -- Lazy expiry keeps the dashboard honest even when the device never claims.
  update public.fingerprint_enrollment_requests r set status='EXPIRED'
    where r.device_id=p_device_id and r.status in ('PENDING','CLAIMED')
      and r.expires_at<=now_at;

  select * into request_row from public.fingerprint_enrollment_requests r
    where r.device_id=p_device_id and r.student_id=p_student_id
    order by r.created_at desc, r.request_id desc limit 1;
  if not found then
    return pg_catalog.jsonb_build_object('result','NONE','device_id',p_device_id,'student_id',p_student_id);
  end if;

  select * into review_row from public.fingerprint_enrollment_reviews rv
    where rv.request_id=request_row.request_id
    order by rv.opened_at desc, rv.review_id desc limit 1;

  return pg_catalog.jsonb_strip_nulls(pg_catalog.jsonb_build_object(
    'result','OK','request_id',request_row.request_id,'status',request_row.status,
    'device_id',request_row.device_id,'student_id',request_row.student_id,
    'template_id',request_row.template_id,'failure_code',request_row.failure_code,
    'completed_at',request_row.completed_at,'created_at',request_row.created_at,
    'expires_at',request_row.expires_at,
    'review_id',review_row.review_id,'review_status',review_row.status,
    'review_resolution',review_row.resolution,'review_opened_at',review_row.opened_at,
    'review_required',review_row.status='OPEN'));
end;
$$;

revoke all on function public.service_get_latest_fingerprint_enrollment(uuid,text,text)
  from public,anon,authenticated;
grant execute on function public.service_get_latest_fingerprint_enrollment(uuid,text,text)
  to service_role;
