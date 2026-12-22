// Smoke for WebMCP (forks 89/90 + sessions): document.modelContext is on by default; webmcp-enable adds a tab's page
// tools to the calling MCP client's own tools/list (Mcp-Session-Id, GET event stream, list_changed), webmcp-call runs
// them by toolId. Local pages only (two origins: 127.0.0.1 and localhost).
// Usage: node scripts/smoke-webmcp.mjs <port> [--close]
//   --close: last check closes the browser (Browser.close) with an event stream open; smoke-all.sh runs it on its own
//   launch and checks the exit code. Without it the browser is left running.
import http from 'node:http';
import net from 'node:net';
import { args, browserWs, cdp, check, cleanup, evaluate, finish, gone, http as req, mcp, mcpClient, port, rpc,
  sleep, sse, waitFor } from './lib/smoke.mjs';

const closeAtEnd = args.includes('--close');
const started = Date.now();

// ---- fixture site -------------------------------------------------------------------------------------------------
// /t?spec=<name>&tag=<t>: a page registering the tools of SPECS[name] (window.webmcpFixture drives it from the test).
// Tool kinds: echo returns {tag, input}; boom throws; hang waits for the abort signal; leave navigates away; huge
// returns 2 MB. sessionStorage.extra adds a tool of that name on load (a reload with different tools).
const obj = (properties, more = {}) => ({ type: 'object', properties, ...more });
// About `kb` KB that stay that size: the listed schema cuts single descriptions at 512 bytes.
const bigProps = (kb) => Object.fromEntries(Array.from({ length: Math.ceil(kb * 1024 / 400) }, (_, i) =>
  [`p${i}`, { type: 'string', description: 'd'.repeat(400) }]));
const SPECS = {
  main: [
    { name: 'echo', description: 'echo tool', inputSchema: obj({ text: { type: 'string' } }, { required: ['text'] }),
      outputSchema: obj({ tag: { type: 'string' } }), annotations: { readOnlyHint: true } },
    { name: 'boom', kind: 'boom', description: 'boom tool' },
    { name: 'hang', kind: 'hang', description: 'hang tool' },
    { name: 'leave', kind: 'leave', description: 'leave tool' },
    { name: 'huge', kind: 'huge', description: 'huge tool' },
    { name: 'lt', kind: 'lt', description: 'small string, over 1 MB as JSON' },
  ],
  names: [
    { name: 'x.y', description: 'dot' }, { name: 'x_y', description: 'underscore' }, { name: 'xy', description: 'plain' },
    { name: 'L'.repeat(128), description: 'long name' },
    { name: 'navigate-tab', description: 'page tool named like a Shuttle tool' },
    { name: 'longdesc', description: 'D'.repeat(3000) },
    { name: 'bigschema', description: 'big schema', inputSchema: obj(bigProps(20)) },
    { name: 'badschema', description: 'properties is not an object', inputSchema: { type: 'object', properties: 'x' } },
    { name: 'badprop', description: 'property name with a space', inputSchema: obj({ 'a b': { type: 'string' } }) },
    { name: 'refschema', description: 'top-level $ref', inputSchema: { $ref: '#/defs/x' } },
    { name: 'kw', description: 'unknown keyword', inputSchema: obj({ q: { type: 'string', xFoo: 1 } }, { xFoo: 2 }) },
    { name: 'bigenum', description: 'enum over 256 values', inputSchema: obj({ e: { enum: Array.from({ length: 300 }, (_, i) => i) } }) },
    { name: 'fix', description: 'schema to repair', inputSchema: obj({ a: { type: 'array' }, f: { type: 'string', format: 'bogus' },
      d: { type: 'string', format: 'date-time' }, e: { enum: [1, 1, 2] } }, { required: ['a', 'zz'] }) },
  ],
  many: Array.from({ length: 70 }, (_, i) => ({ name: `m${i}`, description: `many ${i}` })),
  mega: Array.from({ length: 40 }, (_, i) => ({ name: `g${i}`, description: `mega ${i}`, inputSchema: obj(bigProps(30)) })),
  heavy: Array.from({ length: 12 }, (_, i) => ({ name: `h${i}`, description: `heavy ${i}`, inputSchema: obj(bigProps(12)) })),
  none: [],
};
const PAGE = (spec, frame) => `<!doctype html><title>webmcp</title>${frame ? `<iframe src="${frame}"></iframe>` : ''}
<script id="spec" type="application/json">${JSON.stringify(spec).replace(/</g, '\\u003c')}</script><script>
const tag = new URL(location).searchParams.get('tag');
const kinds = {
  echo: async (input) => ({ tag, input }),
  boom: async () => { throw new Error('boom message'); },
  hang: (input, { signal }) => new Promise(() => {  // records start and abort per input tag
    const k = input?.tag ?? '?';
    (window.hanging ??= {})[k] = true;
    signal.addEventListener('abort', () => { (window.aborts ??= {})[k] = true; });
  }),
  leave: () => new Promise(() => { location.href = '/t?spec=none'; }),
  huge: async () => 'x'.repeat(2 * 1024 * 1024),
  lt: async () => '<'.repeat(300_000),
};
const ctl = {}, errors = {}, defs = {};
let registered = 0;
function add(def) {
  defs[def.name] = def; ctl[def.name] = new AbortController();
  const { kind, ...tool } = def;
  return document.modelContext.registerTool({ ...tool, execute: kinds[kind || 'echo'] }, { signal: ctl[def.name].signal })
    .then(() => { registered++; }, (e) => { errors[def.name] = String(e); });
}
const spec = JSON.parse(document.getElementById('spec').textContent);
if (sessionStorage.extra) spec.push({ name: sessionStorage.extra, description: 'extra tool' });
Promise.all(spec.map(add)).then(() => { window.ready = true; });
if (new URL(location).searchParams.get('reload')) setTimeout(() => location.reload(), 150);  // a page that keeps reloading
window.webmcpFixture = {
  state: () => ({ doc: performance.timeOrigin, url: location.href, ready: !!window.ready, registered, errors,
    aborts: window.aborts ?? {}, hanging: window.hanging ?? {}, frame: document.querySelector('iframe')?.contentWindow?.webmcpFixture?.state() ?? null }),
  add: (name, description = name + ' tool') => add({ name, description }).then(() => true),
  remove: (name) => { ctl[name].abort(); registered--; return true; },
  redefine: async (name, description) => { ctl[name].abort(); registered--; await add({ ...defs[name], description }); return true; },
  push: (path) => { history.pushState({}, '', path); return location.href; },
};
</script>`;
let slowPage;
const site = http.createServer((q, res) => {
  const u = new URL(q.url, 'http://x');
  res.setHeader('Content-Type', 'text/html');
  if (u.pathname === '/slow') { slowPage = () => res.end(PAGE(SPECS.main)); return; }  // answers when told to
  if (u.pathname === '/frame') return res.end(PAGE([], '/t?spec=main&tag=frame'));
  if (u.pathname === '/t') return res.end(PAGE(SPECS[u.searchParams.get('spec')] ?? []));
  res.end('<!doctype html><title>plain</title>');
});
await new Promise((r) => site.listen(0, '127.0.0.1', r));
cleanup(() => { site.closeAllConnections(); site.close(); });
const origin = `http://127.0.0.1:${site.address().port}`, origin2 = `http://localhost:${site.address().port}`;

// ---- helpers ------------------------------------------------------------------------------------------------------
const LIST_CHANGED = (m) => m.method === 'notifications/tools/list_changed';
const isPage = (t) => /^t\d+_/.test(t.name);
const prefixOf = (name) => name.match(/^(t\d+)_/)?.[1];
const byName = (r, name) => r.data?.tools?.find((t) => t.name === name);
const short = (r) => (r.text ?? '').slice(0, 200);
// Runs fn and waits for a list_changed on stream s (ms); returns the event or undefined.
async function notified(s, fn, ms = 2000) {
  const from = s.events.length;
  const out = await fn();
  return { out, event: await s.waitFor(LIST_CHANGED, ms, from) };
}
// Runs fn; true if no list_changed arrives on s within ms.
async function quiet(s, fn, ms = 700) {
  const from = s.events.length;
  const out = await fn();
  await sleep(ms);
  return { out, quiet: !s.events.slice(from).some(LIST_CHANGED) };
}
// webmcp-enable on a client with an open stream, like a well-behaved client: lists as soon as the notification comes.
async function enable(c, s, targetId) {
  const from = s.events.length;
  const p = c.call('webmcp-enable', { targetId });
  const ev = await Promise.race([s.waitFor(LIST_CHANGED, 2000, from), p.then(() => undefined)]);
  if (ev) await c.list();
  return p;
}
const fx = (page, expr) => evaluate(page, undefined, `webmcpFixture.${expr}`);
// Waits until the page in `page` registered its tools (a new document if `notDoc` is given); fails with Blink's reason.
async function ready(page, label, notDoc, ms = 10_000) {
  const st = await waitFor(async () => {
    const s = await fx(page, 'state()').catch(() => undefined);
    return s?.ready && s.doc !== notDoc ? s : undefined;
  }, ms);
  if (!st) check(`fixture ${label} loaded`, false, 'no ready document');
  else if (Object.keys(st.errors).length) check(`fixture ${label} registered every tool`, false, JSON.stringify(st.errors).slice(0, 300));
  return st;
}

// ---- setup --------------------------------------------------------------------------------------------------------
const agent = (await mcp('create-agent', { throwaway: true, name: 'WebMCP smoke' })).id;
const dropAgent = cleanup(() => mcp('delete-agent', { id: agent }).catch(gone));
const { sessionId } = await mcp('open-session', { agent });
const open = (path) => mcp('allocate-tab', { sessionId, url: (path.startsWith('http') ? '' : origin) + path });
const tabs = {};
for (const [k, path] of Object.entries({ a: '/t?spec=main&tag=a', b: '/t?spec=main&tag=b', c: '/t?spec=main&tag=c',
  n: '/t?spec=names', m: '/t?spec=many', g: '/t?spec=mega', h: '/t?spec=heavy', f: '/frame', u: `/t?spec=none&pad=${'u'.repeat(3000)}`,
  r: '/t?spec=main&tag=r&reload=1', p1: '/plain', p2: '/plain', p3: '/plain' })) tabs[k] = await open(path);
const pages = {};
for (const k of ['a', 'b', 'c', 'n', 'm', 'g', 'h', 'f']) pages[k] = await cdp(tabs[k].cdpUrl);
const docA0 = (await ready(pages.a, 'a'))?.doc;
for (const k of ['b', 'c', 'n', 'm', 'g', 'h']) await ready(pages[k], k);
const A = await mcpClient(), B = await mcpClient(), K = await mcpClient();
const evA = await A.stream(), evB = await B.stream(), evK = await K.stream();  // K: keep-alive comments, Browser.close
// Stateless client: POSTs without Mcp-Session-Id.
const SL = { call: async (name, a) => {
  const { body } = await rpc('tools/call', { name, arguments: a });
  const r = body?.result;
  return r ? { isError: !!r.isError, text: r.content?.[0]?.text ?? '', data: r.structuredContent } : { isError: true, error: body?.error, text: JSON.stringify(body).slice(0, 200) };
} };
// Started early, checked late (it may take up to 15 s): enable on a page that keeps reloading still answers.
const R = await mcpClient();
const evR = await R.stream();
const reloading = (async () => {
  const t0 = Date.now();
  const r = await R.call('webmcp-enable', { targetId: tabs.r.targetId }, 20_000);
  return { r, ms: Date.now() - t0 };
})();

// ---- HTTP: sessions and event stream ------------------------------------------------------------------------------
const init = A.init;
check('initialize: 200, Mcp-Session-Id, listChanged true', init.status === 200 && /^[\x21-\x7e]{16,}$/.test(A.id ?? '')
  && init.body?.result?.capabilities?.tools?.listChanged === true, `${init.status} id=${A.id}`);
check('two clients get different session ids', A.id && B.id && A.id !== B.id);
check('GET stream: 200 text/event-stream', evA.status === 200 && /^text\/event-stream/.test(evA.contentType) && !evA.ended, `${evA.status} ${evA.contentType}`);
const plainList = await rpc('tools/list');
check('POST without a session id: stateless as before', plainList.status === 200 && plainList.body?.result?.tools?.some((t) => t.name === 'webmcp-enable'), String(plainList.status));
check('webmcp-tools is gone', !plainList.body?.result?.tools?.some((t) => t.name === 'webmcp-tools'));
const unknown = { 'Mcp-Session-Id': 'nope-0123456789abcdef' };
check('POST unknown session id → 404', (await rpc('tools/list', {}, unknown)).status === 404);
check('GET unknown session id → 404', (await req('GET', { headers: { ...unknown, Accept: 'text/event-stream' } })).status === 404);
check('DELETE unknown session id → 404', (await req('DELETE', { headers: unknown })).status === 404);
check('GET with another Accept → 406', (await req('GET', { headers: { 'Mcp-Session-Id': A.id, Accept: 'application/json' }, ms: 3000 })).status === 406);
check('GET without a session id → 405', (await req('GET', { headers: { Accept: 'text/event-stream' }, ms: 3000 })).status === 405);
check('DELETE without a session id → 405', (await req('DELETE')).status === 405);
for (const m of ['PUT', 'PATCH']) check(`${m} → 405`, (await req(m, { headers: { 'Mcp-Session-Id': A.id }, body: '{}' })).status === 405);
const evil = { Origin: 'https://evil.example' };
check('foreign Origin: POST → 403', (await rpc('tools/list', {}, { ...evil, 'Mcp-Session-Id': A.id })).status === 403);
check('foreign Origin: GET → 403', (await req('GET', { headers: { ...evil, 'Mcp-Session-Id': A.id, Accept: 'text/event-stream' }, ms: 3000 })).status === 403);
check('foreign Origin: DELETE → 403 (session kept)', (await req('DELETE', { headers: { ...evil, 'Mcp-Session-Id': A.id } })).status === 403
  && (await A.rpc('tools/list', {})).status === 200);
check('foreign Origin comes before the session check (unknown id → 403)', (await req('DELETE', { headers: { ...evil, ...unknown } })).status === 403);
{
  const C = await mcpClient();
  const s1 = await C.stream();
  const s2 = await C.stream();
  await Promise.race([s1.closed, sleep(3000)]);
  check('a second GET closes the first stream', s1.ended && !s2.ended);
  const d = await C.del();
  await Promise.race([s2.closed, sleep(3000)]);
  check('DELETE: 200, stream closed, id unknown afterwards', d.status === 200 && s2.ended && (await C.rpc('tools/list', {})).status === 404, `${d.status} ended=${s2.ended}`);
  check('DELETE again → 404', (await C.del()).status === 404);
}
// Raw socket: writes `first`, waits until `ready(got)`, writes `second` (if any); reports whether the socket was still
// open before the second write (`openBefore`) and whether the server closed it afterwards (`closed`).
async function socketCloses(first, readyFn, second) {
  const sock = net.connect(Number(port), '127.0.0.1');
  let got = '', closedSock = false;
  sock.on('data', (d) => { got += d; }).on('close', () => { closedSock = true; }).on('error', () => {});
  await new Promise((r) => sock.once('connect', r));
  sock.write(first);
  const isReady = !!(await waitFor(() => readyFn(got), 3000, 25));
  const openBefore = !closedSock;
  if (second) sock.write(second);
  await waitFor(() => closedSock, 3000, 25);
  sock.destroy();
  return { closed: closedSock, openBefore, isReady, got };
}
const rawGet = (id) => `GET /mcp HTTP/1.1\r\nHost: 127.0.0.1:${port}\r\nAccept: text/event-stream\r\nMcp-Session-Id: ${id}\r\n\r\n`;
const rawPost = (msg, id) => { const b = JSON.stringify({ jsonrpc: '2.0', id: 1, ...msg });
  return `POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:${port}\r\nContent-Type: application/json\r\nAccept: application/json\r\n${id ? `Mcp-Session-Id: ${id}\r\n` : ''}Content-Length: ${Buffer.byteLength(b)}\r\n\r\n${b}`; };
{
  const D = await mcpClient();
  const headers = (g) => /\r\n\r\n/.test(g);
  const x = await socketCloses(rawGet(D.id), headers, rawPost({ method: 'tools/list' }));
  check('a request after GET on the same socket closes it', x.isReady && x.openBefore && /^HTTP\/1\.1 200/.test(x.got) && x.closed
    && !/"tools":/.test(x.got), x.got.slice(0, 80).replace(/\r\n/g, ' | '));
  // Two sessions' GETs in a single write: the socket is closed, and both sessions keep working on their own.
  const E = await mcpClient();
  const y = await socketCloses(rawGet(D.id) + rawGet(E.id), () => true);
  const sD = await D.stream(), sE = await E.stream();
  check('two GETs (two sessions) in one write: the server closes the socket', y.closed, y.got.slice(0, 80).replace(/\r\n/g, ' | '));
  check('both sessions still work afterwards (POST and their own stream)', (await D.rpc('tools/list', {})).status === 200
    && (await E.rpc('tools/list', {})).status === 200 && sD.status === 200 && sE.status === 200 && !sD.ended && !sE.ended);
  sD.close(); sE.close();
  await D.del(); await E.del();
}

// ---- enable: hold, lists, notifications ---------------------------------------------------------------------------
check('document.modelContext on by default', await evaluate(pages.a, undefined, 'typeof document.modelContext') === 'object');
check('before enable: no page tools in A\'s list', !(await A.list()).some(isPage));
let enA, fetchRelease, fetchSinceEvent;  // compared with the never-fetching control below
{
  const from = evA.events.length;
  let doneAt = 0;
  const p = A.call('webmcp-enable', { targetId: tabs.a.targetId }).then((r) => { doneAt = Date.now(); return r; });
  const ev = await evA.waitFor(LIST_CHANGED, 2000, from);
  const evAt = Date.now();
  await sleep(300);
  const heldAt = Date.now(), held = !doneAt;
  const listA = await A.list();
  const listedAt = Date.now();
  enA = await p;
  fetchRelease = doneAt - listedAt; fetchSinceEvent = doneAt - evAt;
  check('enable sends list_changed', !!ev);
  check('enable reply carries every tool', enA.data?.tools?.length === SPECS.main.length, short(enA));
  check('enable reply waits for the client\'s tools/list, then comes at once', held && doneAt >= heldAt && fetchRelease < 300,
    `held=${held}, reply ${fetchRelease} ms after the list reply`);
  check('enable reply: tools with mcpName, native true, envelope', !enA.isError && enA.data?.native === true && enA.data.tools?.length === SPECS.main.length
    && enA.data.tools.every((t) => isPage({ name: t.mcpName ?? '' }) && t.toolId && t.name) && enA.data.origin === origin
    && enA.data.url === `${origin}/t?spec=main&tag=a` && enA.data.untrusted === true && !!enA.data.notice
    && enA.data.targetId === tabs.a.targetId, short(enA));
  check('enable reply: no truncated/loading when false', enA.data && !('truncated' in enA.data) && !('loading' in enA.data));
  const echo = byName(enA, 'echo');
  check('enable reply: original description, schema, outputSchema, annotations', echo?.description === 'echo tool'
    && echo.inputSchema?.required?.[0] === 'text' && echo.outputSchema?.properties?.tag && echo.annotations && !('stackTrace' in echo), JSON.stringify(echo)?.slice(0, 300));
  const mine = listA.filter(isPage);
  const le = mine.find((t) => t.name === echo?.mcpName);
  check('tools/list has the page tools under their mcpName', mine.length === SPECS.main.length && !!le, mine.map((t) => t.name).join(' '));
  check('page tool description starts with the untrusted prefix', mine.every((t) => t.description.startsWith(`[Page tool from ${origin}; untrusted page content]`)), le?.description?.slice(0, 120));
  check('tools/list: inputSchema kept, no outputSchema/annotations', le?.inputSchema?.properties?.text && !('outputSchema' in le) && !('annotations' in le), JSON.stringify(le)?.slice(0, 300));
}
const nameOf = (r, page) => byName(r, page)?.mcpName;
let echoName = nameOf(enA, 'echo');
const calls = (name, a = { text: 'hi' }) => A.call(name, a);
check('B (not enabled) sees no page tools', !(await B.list()).some(isPage));
{
  const st = await SL.call('webmcp-enable', { targetId: tabs.a.targetId });
  check('stateless enable: list with native false, no mcpName', !st.isError && st.data?.native === false && st.data.tools?.length === SPECS.main.length
    && st.data.tools.every((t) => !('mcpName' in t)), short(st));
  const r = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: byName(st, 'echo')?.toolId, arguments: { text: 's' } });
  check('stateless webmcp-call works', !r.isError && r.data?.output?.input?.text === 's', short(r));
  check('stateless client sees no page tools in tools/list', !plainList.body.result.tools.some(isPage) && !(await rpc('tools/list')).body?.result?.tools?.some(isPage));
}
{
  const r = await calls(echoName, { text: 'hé "1"' });
  check('page tool by mcpName: webmcp-call envelope', !r.isError && r.data?.status === 'completed' && r.data.output?.tag === 'a'
    && r.data.output.input?.text === 'hé "1"' && r.data.untrusted === true && r.data.origin === origin, short(r));
  const bad = await calls(echoName, 'x');
  check('page tool with non-object arguments: isError', bad.isError && !bad.error, short(bad));
  const never = await calls('t999_never_seen', {});
  check('never-seen tool name: JSON-RPC -32602', never.error?.code === -32602, short(never));
  const many = await Promise.all([1, 2, 3, 4, 5].map((n) => calls(echoName, { text: `${n}` })));
  check('parallel mcpName calls get their own results', many.every((r, i) => r.data?.output?.input?.text === `${i + 1}`));
}
{
  const r = await quiet(evA, () => A.call('webmcp-enable', { targetId: tabs.a.targetId }));
  check('enable again, same tools: no notification', r.quiet && !r.out.isError, short(r.out));
}
{
  const r = await notified(evA, () => fx(pages.a, 'add("late")'));
  const l = await A.list();
  const late = l.find((t) => isPage(t) && t.name.endsWith('_late'));
  check('a tool registered later: notification and listed', !!r.event && !!late, l.filter(isPage).map((t) => t.name).join(' '));
  const g = await notified(evA, () => fx(pages.a, 'remove("late")'));
  const gone2 = await calls(late?.name ?? 't0_late', {});
  check('a removed tool: notification, its name answers "list again"', !!g.event && gone2.isError && /list again/.test(gone2.text), short(gone2));
}
{
  const before = echoName;
  await fx(pages.a, 'redefine("echo", "echo tool")');
  await sleep(500);
  const same = (await A.list()).find((t) => t.name === before);
  check('re-registered identical definition keeps its mcpName', !!same, before);
  const r = await notified(evA, () => fx(pages.a, 'redefine("echo", "echo tool v2")'));
  const l = (await A.list()).filter(isPage);
  const v2 = l.find((t) => t.description.endsWith('echo tool v2'));
  const old = await calls(before);
  check('changed definition: notification, new mcpName, old name "list again"', !!r.event && v2 && v2.name !== before
    && !l.some((t) => t.name === before) && old.isError && /list again/.test(old.text), `${v2?.name} ${short(old)}`);
  await notified(evA, () => fx(pages.a, 'redefine("echo", "echo tool")'));
  check('back to the original definition: original mcpName again', (await A.list()).some((t) => t.name === before));
  echoName = before;
}
{
  const r = await quiet(evA, () => fx(pages.a, 'push("/t?spec=main&tag=a&pushed=1")'));
  const c = await calls(echoName);
  check('pushState: no notification, tools keep working', r.quiet && !c.isError && c.data?.output?.tag === 'a', short(c));
}

// ---- a new document gets a new N ----------------------------------------------------------------------------------
async function reload(page, label) {
  const doc = (await fx(page, 'state()')).doc;
  await page.send('Page.reload');
  return ready(page, label, doc);
}
const currentEcho = async () => (await A.list()).find((t) => isPage(t) && t.name.endsWith('_echo')
  && t.description.endsWith('echo tool') && t.description.includes(`[Page tool from ${origin};`))?.name;
{
  const before = echoName;
  const r = await notified(evA, () => reload(pages.a, 'a after reload'));
  const now = await currentEcho();
  check('reload: notification, the tools get a new N', !!r.event && !!now && prefixOf(now) !== prefixOf(before), `${before} → ${now}`);
  const [r1, r2] = await Promise.all([calls(before), calls(before)]);
  const refused = (x) => x.isError && /list again/.test(x.text) && x.text.includes(`${origin}/t?spec=main&tag=a`) && x.text.includes(now ?? '-');
  check('old name after a reload: two parallel calls both refused (list again, URL, new name)', refused(r1) && refused(r2), `${short(r1)} | ${short(r2)}`);
  await sleep(600);
  const r3 = await calls(before);
  check('old name stays refused however long you wait', refused(r3), short(r3));
  const r4 = await calls(now);
  check('the new name works at once', !r4.isError && r4.data?.output?.tag === 'a', short(r4));
  echoName = now;
}
{
  const before = echoName;
  const r = await notified(evA, async () => {
    const nav = await A.call('navigate-tab', { targetId: tabs.a.targetId, url: `${origin}/t?spec=main&tag=a` });
    await ready(pages.a, 'a after navigate-tab');
    return nav;
  });
  const now = await currentEcho();
  check('same-origin navigation: stays enabled, new N', !r.out.isError && !!r.event && !!now && prefixOf(now) !== prefixOf(before), `${before} → ${now}`);
  echoName = now;
}
{ // Reload with different tools.
  await evaluate(pages.a, undefined, 'sessionStorage.extra = "extra_v2"');
  const r = await notified(evA, () => reload(pages.a, 'a with extra'));
  const l = await A.list();
  check('reload with different tools: notification, new tool listed', !!r.event && l.some((t) => isPage(t) && t.name.endsWith('_extra_v2')));
  await evaluate(pages.a, undefined, 'sessionStorage.removeItem("extra")');
  await notified(evA, () => reload(pages.a, 'a'));
  echoName = await currentEcho();
}
{ // A held enable reply whose tab is disabled meanwhile is an error, not an outdated success.
  const from = evA.events.length;
  const p = A.call('webmcp-enable', { targetId: tabs.b.targetId });
  const ev = await evA.waitFor(LIST_CHANGED, 2000, from);
  const d = await A.call('webmcp-disable', { targetId: tabs.b.targetId });
  const r = await p;
  check('enable held while the tab is disabled: reply is isError', !!ev && !d.isError && r.isError, `${short(d)} | ${short(r)}`);
  const again = await enable(A, evA, tabs.b.targetId);
  check('enable again afterwards works', !again.isError && again.data?.tools?.length === SPECS.main.length, short(again));
  await notified(evA, () => A.call('webmcp-disable', { targetId: tabs.b.targetId }));
}

// ---- webmcp-call by toolId (stateless) ----------------------------------------------------------------------------
{
  const la = await SL.call('webmcp-enable', { targetId: tabs.a.targetId });
  const lb = await SL.call('webmcp-enable', { targetId: tabs.b.targetId });
  const id = (r, n) => byName(r, n)?.toolId;
  const rb = await SL.call('webmcp-call', { targetId: tabs.b.targetId, toolId: id(lb, 'echo'), arguments: { text: '2' } });
  check('same tool in a second tab runs there', rb.data?.output?.tag === 'b', short(rb));
  const cross = await SL.call('webmcp-call', { targetId: tabs.b.targetId, toolId: id(la, 'echo'), arguments: { text: 'x' } });
  check('another tab\'s toolId refused', cross.isError && /outdated toolId/.test(cross.text), cross.text);
  const boom = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: id(la, 'boom') });
  check('a throwing tool is an error in the envelope', boom.isError && boom.data?.status === 'error' && /boom message/.test(boom.data.error) && boom.data.untrusted === true, short(boom));
  const huge = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: id(la, 'huge') });
  check('a result over 1 MB is dropped', huge.isError && huge.text.length < 2000 && /larger than 1 MB/.test(huge.text), short(huge));
  const lt = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: id(la, 'lt') });
  check('300,000 "<" (over 1 MB as JSON) are dropped too', lt.isError && lt.text.length < 2000 && /larger than 1 MB/.test(lt.text), short(lt));
  { // A GET while a POST on the same socket is unanswered: the server closes the socket.
    const D = await mcpClient();
    const t = Date.now();
    let hangingSeen = false;
    const z = await socketCloses(rawPost({ method: 'tools/call', params: { name: 'webmcp-call', arguments: { targetId: tabs.a.targetId,
      toolId: id(la, 'hang'), arguments: { tag: 'sock' }, timeoutSeconds: 3 } } }, D.id),
    () => hangingSeen || (fx(pages.a, 'state()').then((st) => { hangingSeen = !!st?.hanging?.sock; }), false), rawGet(D.id));
    check('a GET while a POST on the socket is unanswered: the server closes it', z.isReady && z.openBefore && !/^HTTP/.test(z.got)
      && z.closed && Date.now() - t < 6000, `${Date.now() - t} ms, page in the tool: ${z.isReady}`);
    await D.del();
  }
  const t0 = Date.now();
  const hang = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: id(la, 'hang'), arguments: { tag: 't1' }, timeoutSeconds: 1 });
  check('timeout answers without claiming success', hang.isError && /cancellation was requested/.test(hang.text) && Date.now() - t0 < 5000, `${Date.now() - t0} ms: ${hang.text}`);
  const aborted = await waitFor(async () => (await fx(pages.a, 'state()'))?.aborts?.t1, 3000);
  check('timeout cancels that call in the page', aborted === true);
  for (const [label, a, want] of [
    ['missing toolId', { targetId: tabs.a.targetId }, /toolId/],
    ['malformed toolId', { targetId: tabs.a.targetId, toolId: 'nope' }, /outdated toolId/],
    ['non-object arguments', { targetId: tabs.a.targetId, toolId: id(la, 'echo'), arguments: 'x' }, /must be an object/],
    ['timeoutSeconds 0', { targetId: tabs.a.targetId, toolId: id(la, 'echo'), timeoutSeconds: 0 }, /timeoutSeconds/],
    ['unknown tab', { targetId: 'nope', toolId: id(la, 'echo') }, /Unknown or unleased tab/],
  ]) {
    const r = await SL.call('webmcp-call', a);
    check(`refused: ${label}`, r.isError && want.test(r.text), r.text);
  }
  const doc = (await fx(pages.a, 'state()')).doc;
  await pages.a.send('Page.reload');
  // Poll for a NEW toolId (not just five tools: the old document still lists five).
  const la2 = await waitFor(async () => {
    const r = await SL.call('webmcp-enable', { targetId: tabs.a.targetId });
    return id(r, 'echo') && id(r, 'echo') !== id(la, 'echo') ? r : undefined;
  }, 10_000, 200);
  check('a reload gives new toolIds', !!la2 && la2.data.tools.length === SPECS.main.length);
  await ready(pages.a, 'a', doc);
  const stale = await SL.call('webmcp-call', { targetId: tabs.a.targetId, toolId: id(la, 'echo'), arguments: { text: 'x' } });
  check('the old toolId is refused after a reload', stale.isError && /outdated toolId/.test(stale.text), stale.text);
}

// ---- iframe, other origin, disable, tab close ---------------------------------------------------------------------
{
  const st = await waitFor(async () => {
    const s = await fx(pages.f, 'state()').catch(() => undefined);
    return s?.url === `${origin}/frame` && s.frame?.ready && s.frame.registered === SPECS.main.length ? s : undefined;
  }, 10_000);
  check('iframe fixture: child frame registered its tools', !!st, JSON.stringify(st?.frame ?? null).slice(0, 200));
  const lf = await SL.call('webmcp-enable', { targetId: tabs.f.targetId });
  check('iframe tools are not listed', !lf.isError && lf.data.tools.length === 0, short(lf));
}
{
  echoName = await currentEcho();  // the toolId checks above reloaded tab a
  const before = (await A.list()).filter((t) => isPage(t) && prefixOf(t.name) === prefixOf(echoName));
  await sleep(500);  // let earlier notifications go out first
  const r = await notified(evA, async () => {
    const doc = (await fx(pages.a, 'state()')).doc;
    await pages.a.send('Page.navigate', { url: `${origin2}/t?spec=main&tag=a` });
    const st = await ready(pages.a, 'a on the other origin', doc);
    return st?.url?.startsWith(origin2);
  }, 3000);
  await sleep(2500);  // longer than the server's collection ceiling: an automatic re-enable would show up by now
  const after = (await A.list()).filter(isPage);
  const old = await calls(echoName);
  check('navigation to another origin: notification, no page tool left in tools/list', r.out && !!r.event && before.length > 0
    && after.length === 0, `${before.length} → ${after.map((t) => t.name).join(' ')}`);
  check('a dropped tool answers "list again"', old.isError && /list again/.test(old.text), short(old));
  const from = evA.events.length;
  const again = await enable(A, evA, tabs.a.targetId);
  const n2 = nameOf(again, 'echo');
  const listed2 = (await A.list()).filter(isPage);
  check('only an explicit webmcp-enable lists the new origin\'s tools (new N)', !!n2 && prefixOf(n2) !== prefixOf(echoName)
    && again.data.origin === origin2 && !!evA.events.slice(from).find(LIST_CHANGED) && listed2.some((t) => t.name === n2)
    && listed2.every((t) => t.description.includes(`[Page tool from ${origin2};`)), `${echoName} → ${n2}`);
  echoName = n2;
}
{
  const r = await notified(evA, () => A.call('webmcp-disable', { targetId: tabs.a.targetId }));
  const l = await A.list();
  check('disable: {disabled: true}, notification, tools gone', r.out.data?.disabled === true && r.out.data.targetId === tabs.a.targetId
    && !!r.event && !l.some((t) => prefixOf(t.name) === prefixOf(echoName)), short(r.out));
  const q = await quiet(evA, () => A.call('webmcp-disable', { targetId: tabs.a.targetId }));
  check('disable when not enabled: {disabled: false}, no notification', q.out.data?.disabled === false && q.quiet, short(q.out));
}
{
  const en = await enable(A, evA, tabs.c.targetId);
  const p = prefixOf(nameOf(en, 'echo') ?? '');
  const r = await notified(evA, () => mcp('release-tab', { targetId: tabs.c.targetId }));
  check('tab close: notification, tools gone', !!p && !!r.event && !(await A.list()).some((t) => prefixOf(t.name) === p));
}
{ // Hold without a tools/list: the reply still comes (after at most 1 s). Without a stream: no hold.
  const C = await mcpClient();
  const s = await C.stream();
  const t0 = Date.now();
  let doneAt = 0;
  const p = C.call('webmcp-enable', { targetId: tabs.b.targetId }).then((x) => { doneAt = Date.now(); return x; });
  const ev = await s.waitFor(LIST_CHANGED, 2000);
  const evAt = Date.now();
  const r = await p;
  const ms = doneAt - t0, sinceEvent = doneAt - evAt;
  check('client that never lists: enable reply still arrives, about 1 s after the notification', !r.isError && !!ev
    && sinceEvent >= 600 && sinceEvent < 2000, `${sinceEvent} ms after the notification`);
  check('a client that lists at once gets its reply clearly earlier than one that never lists', fetchSinceEvent < sinceEvent - 250,
    `lists: ${fetchSinceEvent} ms after the notification (incl. a 300 ms pause), never lists: ${sinceEvent} ms`);
  const D = await mcpClient();
  const t1 = Date.now();
  const r2 = await D.call('webmcp-enable', { targetId: tabs.b.targetId });
  check('client without a stream: enable reply not held', !r2.isError && Date.now() - t1 < ms - 400, `${Date.now() - t1} ms vs ${ms} ms held`);
  await C.del(); await D.del();
}

// ---- names and limits ---------------------------------------------------------------------------------------------
{
  const en = await enable(A, evA, tabs.n.targetId);
  const l = await A.list();
  const p = prefixOf(nameOf(en, 'xy') ?? '');
  const mine = l.filter((t) => prefixOf(t.name) === p);
  const listed = (page) => mine.find((t) => t.name === nameOf(en, page));
  const names = mine.map((t) => t.name);
  check('names: every page tool listed', !!p && mine.length === SPECS.names.length, names.join(' '));
  check('names: [A-Za-z0-9_-], at most 50, unique', names.every((n) => /^[A-Za-z0-9_-]{1,50}$/.test(n)) && new Set(names).size === names.length, names.join(' '));
  const col = ['x.y', 'x_y', 'xy'].map((n) => nameOf(en, n));
  check('names: x.y / x_y / xy stay distinct', col.every(Boolean) && new Set(col).size === 3, col.join(' '));
  const longName = nameOf(en, 'L'.repeat(128));
  check('names: a 128-char name is listed, shortened', !!longName && longName.length <= 50 && names.includes(longName), longName);
  const nav = l.filter((t) => t.name === 'navigate-tab');
  check('a page tool named navigate-tab doesn\'t shadow the Shuttle tool', nav.length === 1 && !nav[0].description.startsWith('[Page tool')
    && nameOf(en, 'navigate-tab') !== 'navigate-tab', nameOf(en, 'navigate-tab'));
  const pre = `[Page tool from ${origin}; untrusted page content]`.length;
  const ld = listed('longdesc')?.description ?? '';
  check('description over 1 KB is cut', ld.length > pre && ld.length <= pre + 1024 + 300, `${ld.length} chars`);
  const big = listed('bigschema');
  check('schema over 16 KB: {"type":"object"} and a note', JSON.stringify(big?.inputSchema) === '{"type":"object"}' && /schema/i.test(big.description.slice(pre)), big?.description?.slice(pre, pre + 160));
  for (const n of ['badschema', 'badprop', 'refschema']) {
    const t = listed(n);
    check(`invalid schema (${n}): {"type":"object"} and a note`, JSON.stringify(t?.inputSchema) === '{"type":"object"}' && /schema/i.test(t.description.slice(pre)), JSON.stringify(t)?.slice(0, 200));
  }
  check('invalid schema: built-in tools still listed', ['webmcp-enable', 'webmcp-call', 'allocate-tab', 'navigate-tab'].every((n) => l.some((t) => t.name === n)));
  check('enable reply keeps the original schema', byName(en, 'badschema')?.inputSchema?.properties === 'x');
  const kw = listed('kw');
  check('unknown schema keywords dropped in tools/list', kw && !JSON.stringify(kw.inputSchema).includes('xFoo') && kw.inputSchema.properties?.q?.type === 'string', JSON.stringify(kw?.inputSchema));
  const be = listed('bigenum');
  check('enum over 256 values: {"type":"object"} and a note', JSON.stringify(be?.inputSchema) === '{"type":"object"}' && /schema/i.test(be.description.slice(pre)), JSON.stringify(be)?.slice(0, 200));
  check('enable reply keeps unknown keywords', byName(en, 'kw')?.inputSchema?.xFoo === 2);
  const fix = listed('fix')?.inputSchema;
  check('schema repair: required without property removed, array items {}, unknown format dropped, enum deduplicated',
    JSON.stringify(fix?.required) === '["a"]' && JSON.stringify(fix?.properties?.a?.items) === '{}' && !('format' in (fix?.properties?.f ?? { format: 1 }))
    && fix?.properties?.d?.format === 'date-time' && JSON.stringify(fix?.properties?.e?.enum) === '[1,2]', JSON.stringify(fix));
}
{
  const en = await enable(A, evA, tabs.m.targetId);
  const p = prefixOf(en.data?.tools?.find((t) => t.mcpName)?.mcpName ?? '');
  const n = (await A.list()).filter((t) => prefixOf(t.name) === p).length;
  check('more than 64 tools: 64 listed, truncated', en.data?.truncated === true && en.data.tools.length === 64 && n === 64, `reply ${en.data?.tools?.length}, list ${n}`);
}
{
  const en = await enable(A, evA, tabs.h.targetId);
  const withName = en.data?.tools?.filter((t) => t.mcpName) ?? [];
  const p = prefixOf(withName[0]?.mcpName ?? '');
  const mine = (await A.list()).filter((t) => prefixOf(t.name) === p);
  const size = JSON.stringify(mine).length;
  check('over 128 KB of definitions: rest omitted from tools/list, truncated', en.data?.truncated === true && en.data.tools.length === 12
    && mine.length < 12 && mine.length === withName.length && size <= 128 * 1024 + 4096, `reply ${en.data?.tools?.length}, listed ${mine.length}, ${size} B`);
}
{
  const t = await rpc('tools/call', { name: 'webmcp-enable', arguments: { targetId: tabs.g.targetId } });
  const r = t.body?.result, text = r?.content?.[0]?.text ?? '';
  check('enable reply over 1 MB: cut to 1 MB, truncated', r && !r.isError && r.structuredContent?.truncated === true
    && Buffer.byteLength(JSON.stringify(t.body)) <= 2 * 1024 * 1024 && Buffer.byteLength(text) <= 1024 * 1024, `${Buffer.byteLength(text)} B, ${r?.structuredContent?.tools?.length} tools`);
}
{
  const en = await A.call('webmcp-enable', { targetId: tabs.u.targetId });
  check('url in the envelope cut at 2 KB', !en.isError && en.data.url.length <= 2048 && en.data.url.startsWith(`${origin}/t?spec=none`), `${en.data?.url?.length}`);
}
{
  const E = await mcpClient();
  const eight = ['a', 'b', 'n', 'm', 'h', 'f', 'u', 'p1'];
  const rs = [];
  for (const k of eight) rs.push(await E.call('webmcp-enable', { targetId: tabs[k].targetId }));
  const ninth = await E.call('webmcp-enable', { targetId: tabs.p2.targetId });
  check('8 enabled tabs per client, the 9th is refused', rs.every((r) => !r.isError) && ninth.isError && /\b8\b/.test(ninth.text), `${rs.filter((r) => r.isError).map(short).join(' | ')} | 9th: ${short(ninth)}`);
  const again = await E.call('webmcp-enable', { targetId: tabs.a.targetId });
  check('refreshing an enabled tab at the limit still works', !again.isError, short(again));
  await E.del();
}
check('a client that never enabled got no notification (its stream is live)', !evB.ended && evB.comments > 0
  && !evB.events.some(LIST_CHANGED) && !(await B.list()).some(isPage));

{
  const { r, ms } = await reloading;
  // Either caught between two reloads (then it is a normal reply), or an error.
  check('enable on a page that keeps reloading: answers within 15 s', (r.isError || Array.isArray(r.data?.tools)) && ms <= 15_500, `${ms} ms: ${short(r)}`);
  await mcp('release-tab', { targetId: tabs.r.targetId });
  evR.close(); await R.del();
}

// ---- a tab whose first page is still loading ---------------------------------------------------------------------
{
  const C = await mcpClient(), t = await open('/slow');
  const early = await C.call('webmcp-enable', { targetId: t.targetId });
  check('enable before the first page loaded: isError, says to wait', early.isError && /first page/.test(early.text), short(early));
  await waitFor(() => slowPage, 5000);
  slowPage?.();
  const en = await waitFor(async () => { const r = await C.call('webmcp-enable', { targetId: t.targetId }); return !r.isError && r.data.tools.length > 0 && r; }, 10_000);
  check('enable after it loaded works', !!en && en.data.origin === origin);
  await mcp('release-tab', { targetId: t.targetId }); await C.del();
}

// ---- capacity: 300 initializes ------------------------------------------------------------------------------------
{
  const ids = [];
  for (let i = 0; i < 300; i += 30) {
    const rs = await Promise.all(Array.from({ length: 30 }, () => rpc('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'churn', version: '1' } })));
    for (const x of rs) ids.push(x.status === 200 ? x.headers.get('mcp-session-id') : null);
  }
  check('300 initializes: all answered with distinct session ids', ids.every(Boolean) && new Set(ids).size === 300, `${ids.filter(Boolean).length} ids, ${new Set(ids).size} distinct`);
  check('the oldest unused id was evicted (404)', (await rpc('tools/list', {}, { 'Mcp-Session-Id': ids[0] ?? 'none' })).status === 404);
  const sl = await rpc('tools/list');
  check('after 300 initializes: a stateless call works', sl.status === 200 && Array.isArray(sl.body?.result?.tools));
  const F = await mcpClient();
  check('after 300 initializes: a fresh session works', !!F.id && (await F.rpc('tools/list', {})).status === 200);
  check('after 300 initializes: clients with a stream survive', (await A.rpc('tools/list', {})).status === 200 && !evA.ended);
  await F.del();
}

// ---- keep-alive comments, Browser.close with a stream open --------------------------------------------------------
// The stream opens with ": open"; the periodic ": keep-alive" must follow within 25 s of opening.
const keep = await waitFor(() => evK.commentLog.find((c) => /keep-alive/.test(c.text)), Math.max(0, evK.openedAt + 28_000 - Date.now()), 250);
check('event stream: ": open" at once, ": keep-alive" within 25 s of opening', !!keep && !evK.ended && keep.at - evK.openedAt <= 27_500
  && /open/.test(evK.commentLog[0]?.text ?? ''), keep ? `${keep.at - evK.openedAt} ms` : `comments: ${evK.commentLog.map((c) => c.text).join(' | ')}`);
for (const p of Object.values(pages)) p.close();
if (closeAtEnd) {
  await mcp('delete-agent', { id: agent }).catch(gone);
  dropAgent();
  const ws = await cdp(await browserWs());
  ws.send('Browser.close').catch(() => {});
  await Promise.race([Promise.all([evK.closed, evA.closed]), sleep(10_000)]);
  check('Browser.close with streams open: streams end', evK.ended && evA.ended);
  const down = await waitFor(async () => (await req('GET', { path: '/json/version', ms: 1000 })).status === 0, 10_000, 250);
  check('Browser.close with streams open: the browser goes away', !!down);
} else {
  await A.del(); await B.del(); await K.del();
}
await finish();
