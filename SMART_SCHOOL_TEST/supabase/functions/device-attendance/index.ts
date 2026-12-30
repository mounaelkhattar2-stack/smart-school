import { createClient } from 'npm:@supabase/supabase-js@2.119.0';

const url = Deno.env.get('SUPABASE_URL') || '';
const testMode = Deno.env.get('SMART_SCHOOL_TEST_MODE') === 'true';
if (!testMode || url.includes('dnkaxkxncgnrgijrmstx') || url.includes('mounaelkhattar2-stack')) throw new Error('TEST-only backend configuration required.');
const publicKey = Deno.env.get('SUPABASE_ANON_KEY') || '';
const serviceKey = Deno.env.get('SUPABASE_SERVICE_ROLE_KEY') || '';
const options = { auth: { persistSession: false, autoRefreshToken: false } };
const reply = (status: number, body: unknown, requestId: string) => new Response(JSON.stringify({ ...((body && typeof body === 'object') ? body : { error: 'SERVICE_UNAVAILABLE' }), request_id: requestId }), {
  status, headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' },
});
const devicePattern = /^[A-Za-z0-9_-]{1,64}$/;
const eventPattern = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
const uuidPattern = /^[0-9a-f]{8}-[0-9a-f]{4}-[1-5][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
const timestampPattern = /^20\d{2}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/;
const allowed = (action: unknown): action is 'time' | 'attendance' => action === 'time' || action === 'attendance';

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
      if (length > 1024) { await reader.cancel(); throw new Error('Body too large'); }
      chunks.push(value);
    }
  } finally { reader.releaseLock(); }
  const bytes = new Uint8Array(length); let offset = 0;
  for (const chunk of chunks) { bytes.set(chunk, offset); offset += chunk.length; }
  const value = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
  if (!value || Array.isArray(value) || typeof value !== 'object') throw new Error('Invalid JSON');
  return value as Record<string, unknown>;
}

Deno.serve(async (req: Request) => {
  const requestId = crypto.randomUUID();
  if (req.method !== 'POST') return reply(405, { error: 'POST_REQUIRED' }, requestId);
  if (!url || !publicKey || !serviceKey) return reply(503, { error: 'SERVER_NOT_CONFIGURED' }, requestId);
  if (!(req.headers.get('content-type') || '').toLowerCase().split(';', 1)[0].trim().startsWith('application/json')) {
    return reply(415, { error: 'JSON_REQUIRED' }, requestId);
  }
  const authorization = req.headers.get('authorization') || '';
  if (!/^Bearer [^\s]+$/.test(authorization) || authorization.length > 8192) return reply(401, { error: 'AUTH_REQUIRED' }, requestId);
  let body: Record<string, unknown>;
  try { body = await limitedJson(req); } catch { return reply(400, { error: 'INVALID_BODY' }, requestId); }
  const { action, device_id, event_id, template_id, scanned_at, configuration_version } = body;
  if (!allowed(action) || typeof device_id !== 'string' || !devicePattern.test(device_id)) {
    return reply(400, { error: 'INVALID_REQUEST' }, requestId);
  }
  const fields = action === 'time' ? ['action', 'device_id'] : ['action', 'device_id', 'event_id', 'template_id', 'scanned_at', 'configuration_version'];
  if (Object.keys(body).some(key => !fields.includes(key))) return reply(400, { error: 'UNKNOWN_FIELD' }, requestId);
  if (action === 'attendance') {
    if (typeof event_id !== 'string' || !eventPattern.test(event_id) || !Number.isInteger(template_id) ||
      Number(template_id) < 1 || Number(template_id) > 127 || typeof configuration_version !== 'string' || !uuidPattern.test(configuration_version) ||
      typeof scanned_at !== 'string' || !timestampPattern.test(scanned_at) || !Number.isFinite(Date.parse(scanned_at)) ||
      new Date(scanned_at).toISOString().replace('.000Z', 'Z') !== scanned_at) {
      return reply(400, { error: 'INVALID_EVENT' }, requestId);
    }
  }
  try {
    const caller = createClient(url, publicKey, options);
    const { data: { user }, error: authError } = await caller.auth.getUser(authorization.slice(7));
    if (authError || !user) return reply(401, { error: 'INVALID_SESSION' }, requestId);
    const admin = createClient(url, serviceKey, options);
    if (action === 'time') {
      const { data: profile, error: profileError } = await admin.from('profiles').select('id').eq('id', user.id).maybeSingle();
      if (profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
      if (profile) return reply(403, { error: 'DEVICE_NOT_AUTHORIZED' }, requestId);
      const { data, error } = await admin.rpc('service_get_device_time', { p_auth_user_id: user.id, p_device_id: device_id });
      if (error) return reply(error.code === '42501' ? 403 : 503, { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : 'TIME_UNAVAILABLE' }, requestId);
      let lessons: Array<{ day: string; start_time: string; end_time: string; subject_name: string }> = [];
      if (data?.result === 'OK') {
        const { data: dev } = await admin.from('registered_devices').select('class_id').eq('device_id', device_id).maybeSingle();
        if (dev?.class_id) {
          const { data: lessonRows } = await admin.from('lessons')
            .select('day,start_time,end_time,subject_name')
            .eq('class_id', dev.class_id).eq('is_active', true);
          if (Array.isArray(lessonRows)) lessons = lessonRows;
        }
      }
      return reply(data?.message_key === 'RATE_LIMITED' ? 429 : 200, data ? { ...data, lessons } : { error: 'EMPTY_RECEIPT' }, requestId);
    }
    const { data: device, error: deviceError } = await admin.from('registered_devices').select('device_id,class_id,configuration_version').eq('device_id', device_id)
      .eq('auth_user_id', user.id).eq('active', true).is('revoked_at', null).maybeSingle();
    const { data: profile, error: profileError } = await admin.from('profiles').select('id').eq('id', user.id).maybeSingle();
    if (deviceError || profileError) return reply(503, { error: 'LOOKUP_UNAVAILABLE' }, requestId);
    if (!device?.class_id || profile) return reply(403, { error: 'DEVICE_NOT_AUTHORIZED' }, requestId);
    if (device.configuration_version !== configuration_version) return reply(409, { error: 'CONFIGURATION_CHANGED', message_key: 'CONFIGURATION_CHANGED_REVIEW' }, requestId);
    const { data, error } = await admin.rpc('service_submit_device_attendance', {
      p_auth_user_id: user.id, p_device_id: device_id, p_template_id: template_id,
      p_event_id: event_id, p_scanned_at: scanned_at, p_configuration_version: configuration_version,
    });
    if (error) return reply(error.code === '42501' ? 403 : 503, { error: error.code === '42501' ? 'DEVICE_NOT_AUTHORIZED' : 'SUBMISSION_UNAVAILABLE' }, requestId);
    if (!data) return reply(503, { error: 'EMPTY_RECEIPT' }, requestId);
    let student_first_name = '';
    if (data.message_key !== 'UNKNOWN_TEMPLATE') {
      const { data: mapRow } = await admin.from('fingerprint_template_mappings')
        .select('student_id').eq('device_id', device_id).eq('template_id', template_id)
        .eq('active', true).is('revoked_at', null).maybeSingle();
      if (mapRow?.student_id) {
        const { data: stu } = await admin.from('students').select('full_name').eq('student_id', mapRow.student_id).maybeSingle();
        if (stu?.full_name) {
          student_first_name = String(stu.full_name).trim().split(/\s+/)[0].toUpperCase().slice(0, 15);
        }
      }
    }
    const status = data.message_key === 'RATE_LIMITED' ? 429 : (data.message_key === 'CONFIGURATION_CHANGED_REVIEW' || data.permanent_error || data.result === 'REVIEW_REQUIRED') ? 409 : 200;
    return reply(status, { ...data, ...(student_first_name ? { student_first_name } : {}) }, requestId);
  } catch {
    return reply(503, { error: 'SERVICE_UNAVAILABLE' }, requestId);
  }
});
