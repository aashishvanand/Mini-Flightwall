// Thin fetch/XHR wrappers around the board's JSON API. Every call resolves
// to a parsed body or throws an ApiError that says what actually happened
// (HTTP status, the firmware's own error text, or a lost connection), so
// components never mistake a 401 or an HTML error page for something else.

export class ApiError extends Error {
  constructor(message, { status = 0, body = null, network = false } = {}) {
    super(message);
    this.status = status; // 0 for a network failure
    this.body = body;
    this.network = network;
  }
}

async function parseBody(res) {
  const type = res.headers.get('content-type') || '';
  if (type.includes('application/json')) return res.json().catch(() => null);
  return res.text().catch(() => '');
}

function errorText(status, body) {
  if (body && typeof body === 'object' && body.error) return body.error;
  if (status === 401) return 'wrong or missing admin credentials';
  if (status === 403) return 'forbidden';
  return `HTTP ${status}`;
}

async function request(path, options = {}, timeoutMs = 10000) {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  let res;
  try {
    res = await fetch(path, { ...options, signal: ctrl.signal });
  } catch (e) {
    throw new ApiError(e.name === 'AbortError' ? 'request timed out' : 'board unreachable', { network: true });
  } finally {
    clearTimeout(timer);
  }
  const body = await parseBody(res);
  if (!res.ok) throw new ApiError(errorText(res.status, body), { status: res.status, body });
  return body;
}

export const getJson = (path, timeoutMs) => request(path, {}, timeoutMs);
export const getText = (path, timeoutMs) => request(path, {}, timeoutMs);
export const postEmpty = (path) => request(path, { method: 'POST' });

// POST /api/config has PATCH semantics on the board: only the fields sent
// change. Booleans go as explicit "1"/"0" (an absent checkbox no longer
// means "off"). A 422 carries per-field messages in body.errors.
export function postConfig(fields) {
  const params = new URLSearchParams();
  for (const [key, value] of Object.entries(fields)) {
    if (value === undefined || value === null) continue;
    params.set(key, typeof value === 'boolean' ? (value ? '1' : '0') : String(value).trim());
  }
  return request('/api/config', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: params.toString(),
  });
}

// POST /api/setup: switch the board to another WiFi network (form-encoded
// ssid/password). The board answers, then reboots onto it.
export function postWifi(ssid, password) {
  return request('/api/setup', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: new URLSearchParams({ ssid, password }).toString(),
  });
}

// POST /api/login: change the admin login, effective at once. The browser asks
// for the new one on the next protected request.
export function postLogin(fields) {
  return request('/api/login', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: new URLSearchParams(fields).toString(),
  });
}

// Multipart upload with progress (fetch can't report upload progress).
// extraFields go before the file part: the firmware's multipart parser reads
// parts in order, and /api/ota needs "version"/"size" before the file.
// Resolves to the parsed body; rejects with ApiError. A network error after
// every byte was sent sets err.uploadComplete -- for /api/ota that usually
// means the board rebooted into the new image before answering.
export function uploadFile(path, fieldName, file, extraFields = {}, onProgress = () => {}) {
  return new Promise((resolve, reject) => {
    const fd = new FormData();
    for (const [k, v] of Object.entries(extraFields)) fd.append(k, v);
    fd.append(fieldName, file);
    const xhr = new XMLHttpRequest();
    let sentAll = false;
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable) {
        onProgress(e.loaded / e.total);
        sentAll = e.loaded >= e.total;
      }
    };
    xhr.upload.onload = () => {
      sentAll = true;
      onProgress(1);
    };
    xhr.onload = () => {
      const type = xhr.getResponseHeader('content-type') || '';
      let body = xhr.responseText;
      if (type.includes('application/json')) {
        try {
          body = JSON.parse(xhr.responseText);
        } catch {
          body = null;
        }
      }
      if (xhr.status >= 200 && xhr.status < 300) resolve(body);
      else reject(new ApiError(errorText(xhr.status, body), { status: xhr.status, body }));
    };
    xhr.onerror = () => {
      const err = new ApiError('connection lost', { network: true });
      err.uploadComplete = sentAll;
      reject(err);
    };
    xhr.open('POST', path);
    xhr.send(fd);
  });
}

// Runs fn every intervalMs while the tab is visible; pauses in hidden tabs
// and backs off (up to 30s) while calls keep failing. onHealth(failures)
// reports consecutive failures. Returns a stop function.
export function poll(fn, intervalMs, onHealth = () => {}) {
  let stopped = false;
  let timer = null;
  let failures = 0;
  const schedule = (ms) => {
    clearTimeout(timer);
    if (!stopped) timer = setTimeout(tick, ms);
  };
  const tick = async () => {
    if (stopped) return;
    if (document.hidden) return; // resumed by the visibilitychange listener
    try {
      await fn();
      failures = 0;
    } catch {
      failures += 1;
    }
    onHealth(failures);
    schedule(failures ? Math.min(intervalMs * 2 ** failures, 30000) : intervalMs);
  };
  const onVisible = () => {
    if (!document.hidden) schedule(0);
  };
  document.addEventListener('visibilitychange', onVisible);
  tick();
  return () => {
    stopped = true;
    clearTimeout(timer);
    document.removeEventListener('visibilitychange', onVisible);
  };
}
