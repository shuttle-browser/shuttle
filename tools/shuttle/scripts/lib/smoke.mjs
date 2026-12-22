// Shared by the smoke probes (scripts/smoke-*.mjs, check-automation.mjs; run by scripts/smoke-all.sh).
// Probe contract: `node <probe>.mjs <port> [args]`; exit 0 pass, 1 fail, 2 usage, 3 skipped. Probes register their
// agents/sessions with cleanup(); cleanups and open CDP sockets are closed on finish, skip, throw and deadline.
// Deadlines: SHUTTLE_SMOKE_DEADLINE_MS for the whole probe (default 120 s), CALL_MS per CDP/MCP call.
export const port = process.argv[2];
export const args = process.argv.slice(3);
if (!/^\d+$/.test(port ?? '')) { console.error(`usage: node ${process.argv[1]} <port> [args]`); process.exit(2); }
export const base = `http://127.0.0.1:${port}`;
// Frontmost app name from `lsappinfo info -only name` ("LSDisplayName"="Terminal"); '?' = not measurable (fails).
export const parseFront = (out) => out.match(/"(?:LSDisplayName|name)"\s*=\s*"([^"]+)"/)?.[1]?.trim() || '?';
// X11 active window from `xprop -root _NET_ACTIVE_WINDOW` ("... window id # 0x1a00003"): the id, 'none' for 0x0 (no
// active window), '?' = not measurable. Its class from `xprop -id <id> WM_CLASS` ("= \"shuttle\", \"Shuttle\""): 'shuttle,Shuttle'.
export const parseX11Active = (out) => {
  const id = out.match(/window id # (0x[0-9a-f]+)/i)?.[1];
  return !id ? '?' : /^0x0+$/i.test(id) ? 'none' : id;
};
export const parseX11Class = (out) => [...out.matchAll(/"([^"]*)"/g)].map((m) => m[1]).join(',') || '?';
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const CALL_MS = 20_000;
let failed = 0, skipped = 0, ending = false;
const cleanups = [], sockets = new Set(), streams = new Set();

export function check(name, ok, detail = '') {
  if (!ok) failed++;
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${detail ? ` - ${detail}` : ''}`);
  return !!ok;
}
export const skipCheck = (name, reason) => { skipped++; console.log(`SKIP ${name} - ${reason}`); };
// Returns a function that unregisters fn (for a cleanup a probe ran itself, e.g. before closing the browser).
export const cleanup = (fn) => { cleanups.push(fn); return () => { const i = cleanups.indexOf(fn); if (i >= 0) cleanups.splice(i, 1); }; };
// For cleanup steps that may find their object already gone: ignore only "Unknown agent/session/tab" (MCP) errors.
export const gone = (e) => { if (!/^[\w-]+: Unknown (agent|session|or unleased tab)/.test(e?.message ?? '')) throw e; };
async function end(code, msg) {
  if (ending) process.exit(code || 1);  // a throw/deadline during cleanup: don't recurse
  ending = true;
  if (msg) console.log(msg);
  const until = Date.now() + 10_000;  // total cleanup budget
  for (const fn of cleanups.reverse()) {
    try { await Promise.race([fn(), sleep(Math.max(0, until - Date.now())).then(() => { throw new Error('timed out'); })]); }
    catch (e) { console.log(`FAIL cleanup: ${e.message}`); if (code === 0 || code === 3) code = 1; }
  }
  for (const ws of sockets) ws.close();
  for (const s of streams) s.close();
  process.exit(code);
}
export const finish = () => end(failed ? 1 : skipped ? 3 : 0, failed ? `${failed} FAILED` : skipped ? 'SKIPPED (partly)' : 'ALL OK');
export const skip = (reason) => end(3, `SKIP ${reason}`);
export const fail = (msg) => end(1, `FAIL ${msg}`);
process.on('uncaughtException', (e) => fail(e?.stack || e));
process.on('unhandledRejection', (e) => fail(e?.stack || e));
const ms = Number(process.env.SHUTTLE_SMOKE_DEADLINE_MS || 120_000);
setTimeout(() => fail(`deadline: probe ran longer than ${ms} ms`), ms).unref();

// CDP client: send(method, params, sessionId, ms = CALL_MS) resolves with the whole reply ({result} or {error}); other messages land in events.
export function cdp(url) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url);
    const pending = new Map(), events = [];
    let id = 0;
    const t = setTimeout(() => { ws.close(); reject(new Error(`connect timeout ${url}`)); }, CALL_MS);
    const client = { events, ws, close: () => ws.close(),
      send: (method, params = {}, sessionId, ms = CALL_MS) => new Promise((res, rej) => {
        if (ws.readyState !== WebSocket.OPEN) return rej(new Error(`${method}: socket closed`));
        const i = ++id;
        const timer = setTimeout(() => { pending.delete(i); rej(new Error(`${method}: no reply in ${ms} ms`)); }, ms);
        pending.set(i, { res: (m) => { clearTimeout(timer); res(m); }, rej: (e) => { clearTimeout(timer); rej(e); } });
        ws.send(JSON.stringify({ id: i, method, params, ...(sessionId ? { sessionId } : {}) }));
      }) };
    ws.onopen = () => { clearTimeout(t); sockets.add(ws); resolve(client); };
    ws.onerror = () => { clearTimeout(t); reject(new Error(`ws error ${url}`)); };
    ws.onclose = () => { sockets.delete(ws); for (const p of pending.values()) p.rej(new Error('socket closed')); pending.clear(); };
    ws.onmessage = (e) => {
      const m = JSON.parse(e.data), p = m.id && pending.get(m.id);
      if (p) { pending.delete(m.id); p.res(m); } else events.push(m);
    };
  });
}
export const json = async (path) => {
  const r = await fetch(base + path, { signal: AbortSignal.timeout(CALL_MS) });
  if (!r.ok) throw new Error(`GET ${path}: HTTP ${r.status}`);
  return r.json();
};
export const browserWs = async () => (await json('/json/version')).webSocketDebuggerUrl;
export const evaluate = async (client, sessionId, expression) =>
  (await client.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }, sessionId)).result?.result?.value;

// MCP: rpc() returns {status, body}; mcp() calls a tool and throws on HTTP, JSON-RPC and tool errors.
let rpcId = 0;
// rpc() also returns the response headers (a Headers object); a reply sent as an event stream is unwrapped to its last
// JSON-RPC message.
export async function rpc(method, params, headers = {}, url = base, ms = CALL_MS) {
  const r = await fetch(`${url}/mcp`, { method: 'POST', signal: AbortSignal.timeout(ms),
    headers: { 'Content-Type': 'application/json', Accept: 'application/json, text/event-stream', ...headers },
    body: JSON.stringify({ jsonrpc: '2.0', id: ++rpcId, method, ...(params ? { params } : {}) }) });
  let text = await r.text();
  if (/^text\/event-stream/.test(r.headers.get('content-type') ?? '')) text = parseSse(text).events.at(-1) ?? '';
  try { return { status: r.status, headers: r.headers, body: text ? JSON.parse(text) : null }; }
  catch { return { status: r.status, headers: r.headers, body: text }; }
}
export async function mcp(name, args = {}) {
  const { status, body } = await rpc('tools/call', { name, arguments: args });
  if (status !== 200 || !body?.result) throw new Error(`${name}: HTTP ${status} ${JSON.stringify(body?.error ?? body).slice(0, 200)}`);
  if (body.result.isError) throw new Error(`${name}: ${body.result.content?.[0]?.text}`);
  return body.result.structuredContent ?? body.result;
}

// Polls fn() until it returns a truthy value or ms pass; returns that value (undefined on timeout).
export async function waitFor(fn, ms, step = 100) {
  for (const end = Date.now() + ms; ; await sleep(step)) {
    const v = await fn();
    if (v || Date.now() >= end) return v;
  }
}
// Any HTTP method on a path (default /mcp): {status, headers, text}; never throws on an HTTP status (status 0 = no reply).
export async function http(method, { path = '/mcp', headers = {}, body, url = base, ms = CALL_MS } = {}) {
  try {
    const r = await fetch(url + path, { method, headers, body, signal: AbortSignal.timeout(ms) });
    return { status: r.status, headers: r.headers, text: await r.text() };
  } catch (e) { return { status: 0, headers: new Headers(), text: String(e) }; }
}
// Event stream (SSE) text of complete events → {events: data payloads, comments: count of comment lines, commentTexts}.
export function parseSse(text) {
  const out = { events: [], comments: 0, commentTexts: [] };
  for (const b of text.replace(/\r\n/g, '\n').split(/\n\n+/)) {
    const data = [];
    for (const line of b.split('\n')) {
      if (line.startsWith(':')) { out.comments++; out.commentTexts.push(line.slice(1).trim()); }
      else if (line.startsWith('data:')) data.push(line.slice(5).replace(/^ /, ''));
    }
    if (data.length) out.events.push(data.join('\n'));
  }
  return out;
}
// Opens a GET event stream. Returns {status, contentType, events (parsed JSON messages), comments, commentLog
// ([{text, at}]), openedAt (response headers received), ended, closed (promise), waitFor(pred, ms, from) → the first
// event since index `from` matching pred (or undefined), close()}.
export async function sse(headers = {}, { url = base, path = '/mcp', ms = CALL_MS } = {}) {
  const ctl = new AbortController();
  const t = setTimeout(() => ctl.abort(), ms);
  let r;
  try { r = await fetch(url + path, { method: 'GET', headers: { Accept: 'text/event-stream', ...headers }, signal: ctl.signal }); }
  catch (e) { clearTimeout(t); return { status: 0, error: String(e), events: [], comments: 0, commentLog: [], openedAt: 0, ended: true, closed: Promise.resolve(), close() {}, waitFor: async () => undefined }; }
  clearTimeout(t);
  const s = { status: r.status, contentType: r.headers.get('content-type') ?? '', headers: r.headers, events: [], comments: 0,
    commentLog: [], openedAt: Date.now(), ended: false,
    close: () => { ctl.abort(); streams.delete(s); } };
  streams.add(s);
  if (!r.ok || !/^text\/event-stream/.test(s.contentType)) {
    s.text = await r.text().catch(() => ''); s.ended = true; s.closed = Promise.resolve(); streams.delete(s); return s;
  }
  s.closed = (async () => {
    const dec = new TextDecoder();
    let buf = '';
    try {
      for await (const chunk of r.body) {
        buf += dec.decode(chunk, { stream: true });
        const i = buf.lastIndexOf('\n\n');
        if (i < 0) continue;
        const p = parseSse(buf.slice(0, i + 2));
        buf = buf.slice(i + 2);
        s.comments += p.comments;
        for (const text of p.commentTexts) s.commentLog.push({ text, at: Date.now() });
        for (const e of p.events) { try { s.events.push(JSON.parse(e)); } catch { s.events.push({ unparsed: e }); } }
      }
    } catch {}
    s.ended = true; streams.delete(s);
  })();
  s.waitFor = (pred = () => true, wait = 2000, from = 0) => waitFor(() => s.events.slice(from).find(pred), wait, 25);
  return s;
}
export const INIT = { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'smoke', version: '1' } };
// An MCP client with a session (Mcp-Session-Id). id is null if initialize didn't return one. headers go on every
// request (e.g. a network token). call() returns {isError, text, data, error (JSON-RPC error)}.
export async function mcpClient({ url = base, headers = {} } = {}) {
  const init = await rpc('initialize', INIT, headers, url);
  const id = init.headers?.get('mcp-session-id') ?? null;
  const h = () => ({ ...headers, ...(id ? { 'Mcp-Session-Id': id } : {}) });
  const c = { id, init, url,
    rpc: (method, params, ms) => rpc(method, params, h(), url, ms),
    async call(name, args, ms) {
      const { status, body } = await c.rpc('tools/call', { name, arguments: args }, ms);
      const r = body?.result;
      if (!r) return { isError: true, status, error: body?.error, text: JSON.stringify(body?.error ?? body).slice(0, 300) };
      return { isError: !!r.isError, status, text: r.content?.[0]?.text ?? '', data: r.structuredContent };
    },
    async list() {
      const { body } = await c.rpc('tools/list', {});
      if (!Array.isArray(body?.result?.tools)) throw new Error(`tools/list: ${JSON.stringify(body).slice(0, 200)}`);
      return body.result.tools;
    },
    stream: (more = {}) => sse({ ...h(), ...more }, { url }),
    del: () => http('DELETE', { url, headers: h() }) };
  if (id) await http('POST', { url, headers: { 'Content-Type': 'application/json', ...h() },
    body: JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) });
  return c;
}
