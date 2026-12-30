import { createClient } from 'npm:@supabase/supabase-js@2.119.0';

const url = Deno.env.get('SUPABASE_URL') || '';
const testMode = Deno.env.get('SMART_SCHOOL_TEST_MODE') === 'true';
if (!testMode || url.includes('dnkaxkxncgnrgijrmstx') || url.includes('mounaelkhattar2-stack')) throw new Error('TEST-only backend configuration required.');
const publicKey = Deno.env.get('SUPABASE_ANON_KEY') || '';
const serviceKey = Deno.env.get('SUPABASE_SERVICE_ROLE_KEY') || '';
const options = { auth: { persistSession: false, autoRefreshToken: false } };
const uuidPattern = /^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
const devicePattern = /^[A-Za-z0-9_-]{1,64}$/;
const failureCodes = new Set([
  'FINGERPRINT_EXISTS', 'INVALID_CAPTURE', 'INCOMPLETE_ENROLLMENT',
  'SENSOR_COMMUNICATION', 'NO_SLOT_AVAILABLE', 'TEMPLATE_STATE_UNCERTAIN',
  'SLOT_MAPPING_MISMATCH', 'MAX_TEMPLATES_REACHED',
]);
const reviewFailureCodes = new Set([
  'TEMPLATE_STATE_UNCERTAIN', 'MAPPING_CONFLICT', 'STUDENT_UNAVAILABLE', 'SLOT_MAPPING_MISMATCH',
]);
const resolutions = new Set(['TEMPLATE_MAPPED', 'TEMPLATE_REMOVED', 'SENSOR_VERIFIED_FREE']);
const cors = {
  'Access-Control-Allow-Origin': (Deno.env.get('SMART_SCHOOL_TEST_ALLOWED_ORIGIN') || 'http://127.0.0.1:5173'),
  'Access-Control-Allow-Headers': 'authorization, apikey, content-type, x-client-info',
  'Access-Control-Allow-Methods': 'POST, OPTIONS',
  'Vary': 'Origin',
};

// Every RPC receipt that carries a request already returns its own request_id.
// Never synthesise one: a random UUID in an error body reads like a real
// enrollment request and would mislead the dashboard or the device.
function reply(status: number, body: Record<string, unknown>, requestId: string): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: {
      ...cors, 'Content-Type': 'application/json', 'Cache-Control': 'no-store',
      'X-Request-Id': requestId,
    },
  });
}

async function limitedJson(req: Request): Promise<Record<string, unknown>> {
  if (!req.body) throw new Error('Invalid body');
  const reader = req.body.getReader();
  const chunks: Uint8Array[] = [];
  let length = 0;
  try {
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      length += value.length;
      if (length > 2048) { await reader.cancel(); throw new Error('Body too large'); }
      chunks.push(value);
    }
  } finally { reader.releaseLock(); }
  const bytes = new Uint8Array(length);
  let offset = 0;
  for (const chunk of chunks) { bytes.set(chunk, offset); offset += chunk.length; }
  const value = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
  if (!value || Array.isArray(value) || typeof value !== 'object') throw new Error('Invalid JSON');
  return value as Record<string, unknown>;
}

Deno.serve(async (req: Request) => {
  const requestId = crypto.randomUUID();
  if (req.method === 'OPTIONS') return new Response(null, { status: 204, headers: cors });
  if (req.method !== 'POST') return reply(405, { error: 'POST_REQUIRED' }, requestId);
  if (!url || !publicKey || !serviceKey) return reply(503, { error: 'SERVER_NOT_CONFIGURED' }, requestId);
  if (!(req.headers.get('content-type') || '').toLowerCase().split(';', 1)[0].trim().startsWith('application/json')) {
    return reply(415, { error: 'JSON_REQUIRED' }, requestId);
  }
  const authorization = req.headers.get('authorization') || '';
  if (!/^Bearer [^\s]+$/.test(authorization) || authorization.length > 8192) {
    return reply(401, { error: 'AUTH_REQUIRED' }, requestId);
  }

  let body: Record<string, unknown>;
  try { body = await limitedJson(req); } catch { return reply(400, { error: 'INVALID_BODY' }, requestId); }
  const action = body.action;
  const allowedFields: Record<string, string[]> = {
    start: ['action', 'device_id', 'student_id'],
    latest: ['action', 'device_id', 'student_id'],
    reviews: ['action', 'device_id'],
    resolve: ['action', 'review_id', 'resolution', 'notes'],
    status: ['action', 'request_id'],
    claim: ['action', 'device_id'],
    list_mappings: ['action', 'device_id'],
    check_duplicate: ['action', 'device_id', 'request_id', 'template_id'],
    complete: ['action', 'device_id', 'request_id', 'template_id'],
    fail: ['action', 'device_id', 'request_id', 'failure_code'],
  };
  if (typeof action !== 'string' || !allowedFields[action]) return reply(400, { error: 'INVALID_ACTION' }, requestId);
  if (Object.keys(body).some(key => !allowedFields[action].includes(key))) return reply(400, { error: 'UNKNOWN_FIELD' }, requestId);
  if (['start', 'latest', 'reviews', 'claim', 'list_mappings', 'check_duplicate', 'complete', 'fail'].includes(action) &&
      (typeof body.device_id !== 'string' || !devicePattern.test(body.device_id))) {
    return reply(400, { error: 'INVALID_DEVICE_ID' }, requestId);
  }
  if (['status', 'complete', 'check_duplicate', 'fail'].includes(action) &&
      (typeof body.request_id !== 'string' || !uuidPattern.test(body.request_id))) {
    return reply(400, { error: 'INVALID_REQUEST_ID' }, requestId);
  }
  if (action === 'resolve') {
    if (typeof body.review_id !== 'string' || !uuidPattern.test(body.review_id)) {
      return reply(400, { error: 'INVALID_REVIEW_ID' }, requestId);
    }
    if (typeof body.resolution !== 'string' || !resolutions.has(body.resolution)) {
      return reply(400, { error: 'INVALID_RESOLUTION' }, requestId);
    }
    if (body.notes !== undefined && (typeof body.notes !== 'string' || body.notes.length > 500)) {
      return reply(400, { error: 'INVALID_NOTES' }, requestId);
    }
  }
  if (['start', 'latest'].includes(action) && (typeof body.student_id !== 'string' || body.student_id.length < 1 || body.student_id.length > 100)) {
    return reply(400, { error: 'INVALID_STUDENT_ID' }, requestId);
  }
  if (['complete', 'check_duplicate'].includes(action) &&
      (!Number.isInteger(body.template_id) || Number(body.template_id) < 1 || Number(body.template_id) > 127)) {
    return reply(400, { error: 'INVALID_TEMPLATE_ID' }, requestId);
  }
  if (action === 'fail' && (typeof body.failure_code !== 'string' || !failureCodes.has(body.failure_code))) {
    return reply(400, { error: 'INVALID_FAILURE_CODE' }, requestId);
  }

  try {
    const caller = createClient(url, publicKey, options);
    const { data: { user }, error: authError } = await caller.auth.getUser(authorization.slice(7));
    if (authError || !user) return reply(401, { error: 'INVALID_SESSION' }, requestId);
    const admin = createClient(url, serviceKey, options);

    if (action === 'start' || action === 'status' || action === 'latest') {
      const { data: profile, error: profileError } = await admin.from('profiles')
        .select('id,role,status').eq('id', user.id).maybeSingle();
      if (profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
      if (profile?.role !== 'DIRECTION' || profile.status !== 'ACTIVE') return reply(403, { error: 'DIRECTION_NOT_AUTHORIZED' }, requestId);

      // The device migration revokes every direct table read for authenticated
      // users, so this is the only durable way for a new browser session to
      // discover an enrollment that still needs an operator decision.
      if (action === 'latest') {
        const { data, error } = await admin.rpc('service_get_latest_fingerprint_enrollment', {
          p_requesting_user_id: user.id, p_device_id: body.device_id, p_student_id: body.student_id,
        });
        if (error) return reply(error.code === '42501' ? 403 : error.code === '22023' ? 400 : 503,
          { error: error.code === '42501' ? 'DIRECTION_NOT_AUTHORIZED' : error.code === '22023' ? 'STUDENT_OR_DEVICE_UNAVAILABLE' : 'ENROLLMENT_UNAVAILABLE' }, requestId);
        if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
        return reply(200, data, requestId);
      }

      if (action === 'start') {
        const { data, error } = await admin.rpc('service_start_fingerprint_enrollment', {
          p_requesting_user_id: user.id, p_device_id: body.device_id, p_student_id: body.student_id,
        });
        if (error) return reply(error.code === '42501' ? 403 : error.code === '22023' ? 409 : 503,
          { error: error.code === '42501' ? 'ENROLLMENT_NOT_AUTHORIZED' : error.code === '22023' ? 'STUDENT_OR_DEVICE_UNAVAILABLE' : 'ENROLLMENT_UNAVAILABLE' }, requestId);
        if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
        if (data.result === 'DEVICE_BUSY') return reply(409, { error: 'DEVICE_BUSY' }, requestId);
        if (data.result === 'ALREADY_ENROLLED') return reply(409, { error: 'STUDENT_ALREADY_ENROLLED' }, requestId);
        // The pilot allowlist is a server control, not a UI hint. A student who
        // is not on it must be refused with a distinct code so Direction does
        // not read it as a transient device problem.
        if (data.result === 'STUDENT_NOT_ALLOWED') return reply(403, {
          error: 'STUDENT_NOT_IN_PILOT', failure_code: 'STUDENT_NOT_ALLOWED',
        }, requestId);
        if (data.result === 'MAX_TEMPLATES_REACHED') return reply(409, {
          error: 'MAX_TEMPLATES_REACHED', failure_code: 'MAX_TEMPLATES_REACHED',
          ...(Number.isInteger(data.template_count) ? { template_count: data.template_count } : {}),
          ...(Number.isInteger(data.max_templates) ? { max_templates: data.max_templates } : {}),
        }, requestId);
        if (data.result === 'REVIEW_REQUIRED') return reply(409, { error: 'ENROLLMENT_REVIEW_REQUIRED', failure_code: data.failure_code }, requestId);
        return reply(data.result === 'QUEUED' ? 200 : 503, data, requestId);
      }

      const { data, error } = await admin.rpc('service_get_fingerprint_enrollment_status', {
        p_requesting_user_id: user.id, p_request_id: body.request_id,
      });
      if (error) return reply(error.code === '42501' ? 403 : error.code === 'P0002' ? 404 : 503,
        { error: error.code === '42501' ? 'DIRECTION_NOT_AUTHORIZED' : error.code === 'P0002' ? 'REQUEST_NOT_FOUND' : 'STATUS_UNAVAILABLE' }, requestId);
      return data ? reply(200, data, requestId) : reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
    }

    if (action === 'reviews') {
      // An open review blocks the whole terminal, but Direction could only find
      // it by guessing which student caused it. This lists the open reviews for
      // the configured device so a stuck terminal is visible from the dashboard.
      const { data: profile, error: profileError } = await admin.from('profiles')
        .select('id,role,status').eq('id', user.id).maybeSingle();
      if (profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
      if (profile?.role !== 'DIRECTION' || profile.status !== 'ACTIVE') return reply(403, { error: 'DIRECTION_NOT_AUTHORIZED' }, requestId);
      const { data: device, error: deviceError } = await admin.from('registered_devices')
        .select('device_id').eq('device_id', body.device_id).eq('active', true)
        .is('revoked_at', null).not('class_id', 'is', null).maybeSingle();
      if (deviceError) return reply(503, { error: 'DEVICE_LOOKUP_UNAVAILABLE' }, requestId);
      if (!device) return reply(403, { error: 'DEVICE_NOT_REGISTERED' }, requestId);
      const { data: reviews, error: reviewError } = await admin.from('fingerprint_enrollment_reviews')
        .select('review_id,student_id,request_id,template_id,failure_code,opened_at')
        .eq('device_id', body.device_id).eq('status', 'OPEN')
        .order('opened_at', { ascending: true }).limit(50);
      if (reviewError) return reply(503, { error: 'REVIEW_LOOKUP_UNAVAILABLE' }, requestId);
      const studentIds = [...new Set((reviews || [])
        .map((review: Record<string, unknown>) => review.student_id)
        .filter((id: unknown): id is string => typeof id === 'string'))];
      const students = new Map<string, { full_name?: string; class_id?: string }>();
      if (studentIds.length) {
        const { data: studentRows, error: studentError } = await admin.from('students')
          .select('student_id,full_name,class_id').in('student_id', studentIds);
        if (studentError) return reply(503, { error: 'STUDENT_LOOKUP_UNAVAILABLE' }, requestId);
        for (const row of studentRows || []) {
          if (typeof row.student_id === 'string') {
            students.set(row.student_id, { full_name: row.full_name, class_id: row.class_id });
          }
        }
      }
      const rows = (reviews || []).map((review: Record<string, unknown>) => {
        const student = students.get(String(review.student_id));
        return {
          review_id: review.review_id, student_id: review.student_id,
          student_name: student?.full_name ?? null, class_id: student?.class_id ?? null,
          request_id: review.request_id, template_id: review.template_id ?? null,
          failure_code: review.failure_code, opened_at: review.opened_at,
        };
      });
      return reply(200, { result: 'OK', device_id: body.device_id, reviews: rows }, requestId);
    }

    if (action === 'resolve') {
      const { data: profile, error: profileError } = await admin.from('profiles')
        .select('id,role,status').eq('id', user.id).maybeSingle();
      if (profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
      if (profile?.role !== 'DIRECTION' || profile.status !== 'ACTIVE') return reply(403, { error: 'DIRECTION_NOT_AUTHORIZED' }, requestId);
      const { data, error } = await admin.rpc('service_resolve_fingerprint_enrollment_review', {
        p_requesting_user_id: user.id, p_review_id: body.review_id,
        p_resolution: body.resolution, p_notes: body.notes ?? null,
      });
      if (error) return reply(error.code === '42501' ? 403 : error.code === 'P0002' ? 404 : error.code === '22023' ? 409 : 503,
        { error: error.code === '42501' ? 'DIRECTION_NOT_AUTHORIZED' : error.code === 'P0002' ? 'REVIEW_NOT_FOUND' : error.code === '22023' ? 'REVIEW_RESOLUTION_REFUSED' : 'REVIEW_UNAVAILABLE' }, requestId);
      if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
      return reply(data.result === 'RESOLVED' || data.result === 'ALREADY_RESOLVED' ? 200 : 409, data, requestId);
    }

    if (action === 'claim') {
      const { data, error } = await admin.rpc('service_claim_fingerprint_enrollment', {
        p_auth_user_id: user.id, p_device_id: body.device_id,
      });
      if (error) return reply(error.code === '42501' ? 403 : 503,
        { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : 'CLAIM_UNAVAILABLE' }, requestId);
      return data ? reply(200, data, requestId) : reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
    }

    if (action === 'list_mappings') {
      const { data: profile, error: profileError } = await admin.from('profiles')
        .select('id').eq('id', user.id).maybeSingle();
      if (profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
      if (profile) return reply(403, { error: 'DEVICE_NOT_AUTHORIZED' }, requestId);

      const { data: device, error: deviceError } = await admin.from('registered_devices')
        .select('device_id').eq('device_id', body.device_id).eq('auth_user_id', user.id)
        .eq('active', true).is('revoked_at', null).not('class_id', 'is', null).maybeSingle();
      if (deviceError) return reply(503, { error: 'DEVICE_LOOKUP_UNAVAILABLE' }, requestId);
      if (!device) return reply(403, { error: 'DEVICE_NOT_AUTHORIZED' }, requestId);

      const { data: mappings, error: mappingError } = await admin.from('fingerprint_template_mappings')
        .select('template_id').eq('device_id', body.device_id).eq('active', true)
        .is('revoked_at', null).order('template_id', { ascending: true });
      if (mappingError) return reply(503, { error: 'MAPPING_LOOKUP_UNAVAILABLE' }, requestId);

      const template_ids: number[] = [];
      const seenTemplateIds = new Set<number>();
      for (const mapping of mappings || []) {
        const templateId = mapping.template_id;
        if (!Number.isInteger(templateId) || templateId < 1 || templateId > 127 || seenTemplateIds.has(templateId)) {
          return reply(503, { error: 'MAPPING_DATA_UNAVAILABLE' }, requestId);
        }
        seenTemplateIds.add(templateId);
        template_ids.push(templateId);
      }
      return reply(200, { result: 'OK', template_ids }, requestId);
    }

    if (action === 'check_duplicate') {
      const { data, error } = await admin.rpc('service_check_fingerprint_enrollment_duplicate', {
        p_auth_user_id: user.id, p_device_id: body.device_id,
        p_request_id: body.request_id, p_template_id: body.template_id,
      });
      if (error) return reply(error.code === '42501' ? 403 : error.code === '22023' ? 400 : 503,
        { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : error.code === '22023' ? 'INVALID_DUPLICATE_CHECK' : 'DUPLICATE_CHECK_UNAVAILABLE' }, requestId);
      if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
      if (data.result === 'ALLOW_DUPLICATE') {
        return reply(200, {
          result: 'ALLOW_DUPLICATE', request_id: body.request_id,
          template_id: data.template_id, template_count: data.template_count,
          max_templates: data.max_templates,
        }, requestId);
      }
      if (data.result === 'FINGERPRINT_EXISTS') {
        return reply(409, { result: 'FINGERPRINT_EXISTS', request_id: body.request_id }, requestId);
      }
      if (data.result === 'MAX_TEMPLATES_REACHED') {
        // This is an authoritative answer, not a transport failure: the device
        // must read the count and limit to display the explicit refusal, so it
        // is returned as 200 with the server numbers unchanged.
        const validCapReceipt = data.request_id === body.request_id &&
          data.template_id === body.template_id && data.failure_code === 'MAX_TEMPLATES_REACHED' &&
          Number.isInteger(data.template_count) && Number.isInteger(data.max_templates) &&
          data.max_templates >= 1 && data.max_templates <= 5 &&
          data.template_count >= 0 && data.template_count <= 127;
        if (!validCapReceipt) return reply(503, { error: 'INVALID_CAP_RECEIPT' }, requestId);
        return reply(200, {
          result: 'MAX_TEMPLATES_REACHED', failure_code: 'MAX_TEMPLATES_REACHED',
          request_id: body.request_id, template_id: body.template_id,
          template_count: data.template_count, max_templates: data.max_templates,
        }, requestId);
      }
      return reply(data.result === 'ALLOW_DUPLICATE' ? 200 : 409, data, requestId);
    }

    if (action === 'complete') {
      const { data, error } = await admin.rpc('service_complete_fingerprint_enrollment', {
        p_auth_user_id: user.id, p_device_id: body.device_id,
        p_request_id: body.request_id, p_template_id: body.template_id,
      });
      if (error) return reply(error.code === '42501' ? 403 : 503,
        { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : 'COMPLETION_UNAVAILABLE' }, requestId);
      if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
      if (data.result === 'MAPPING_CONFLICT') return reply(409, data, requestId);
      if (data.result !== 'ENROLLED') return reply(409, data, requestId);
      return reply(200, data, requestId);
    }

    const { data, error } = await admin.rpc('service_fail_fingerprint_enrollment', {
      p_auth_user_id: user.id, p_device_id: body.device_id,
      p_request_id: body.request_id, p_failure_code: body.failure_code,
    });
    if (error) return reply(error.code === '42501' ? 403 : error.code === 'P0002' ? 404 : 503,
      { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : error.code === 'P0002' ? 'REQUEST_NOT_FOUND' : 'FAILURE_UNAVAILABLE' }, requestId);
    if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
    if (data.result === 'REVIEW_REQUIRED' || data.result === 'REVIEW_RESOLVED') {
      const validReview = data.request_id === body.request_id && uuidPattern.test(data.review_id) &&
        reviewFailureCodes.has(data.failure_code) &&
        (data.template_id === null || data.template_id === undefined ||
          (Number.isInteger(data.template_id) && data.template_id >= 1 && data.template_id <= 127)) &&
        ((data.result === 'REVIEW_REQUIRED' && data.review_status === 'OPEN') ||
          (data.result === 'REVIEW_RESOLVED' && data.review_status === 'RESOLVED'));
      if (!validReview) return reply(503, { error: 'INVALID_REVIEW_RECEIPT' }, requestId);
      return reply(200, { result: data.result, request_id: body.request_id,
        review_id: data.review_id, failure_code: data.failure_code,
        template_id: data.template_id ?? null, review_status: data.review_status,
        request_status: data.request_status }, requestId);
    }
    if (data.result === 'ALREADY_ENROLLED') {
      const validCompletedReceipt = data.request_id === body.request_id &&
        data.request_status === 'COMPLETED' && Number.isInteger(data.template_id) &&
        data.template_id >= 1 && data.template_id <= 127;
      if (!validCompletedReceipt) return reply(503, { error: 'INVALID_COMPLETED_RECEIPT' }, requestId);
      return reply(200, {
        result: 'ALREADY_ENROLLED', request_id: body.request_id,
        request_status: 'COMPLETED', template_id: data.template_id,
      }, requestId);
    }
    return reply(200, data, requestId);
  } catch {
    return reply(503, { error: 'SERVICE_UNAVAILABLE' }, requestId);
  }
});
