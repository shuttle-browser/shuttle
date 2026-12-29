// Smoke test for per-session CDP endpoints (docs/MCP.md "Per-session CDP endpoint").
// Usage: node scripts/smoke-session-cdp.mjs <port>   (run by scripts/smoke-all.sh)
//   Raw CDP checks need nothing. Optional: PLAYWRIGHT_CORE=/path/to/node_modules/playwright-core
//   and AGENT_BROWSER=/path/to/agent-browser add Playwright / agent-browser checks.
// Checks: session endpoint sees only its tabs, foreign attach rejected, auto-attach doesn't
// stall foreign tabs, createTarget leases a tab, cookies are the agent's, page endpoints are
// scoped too, viewport on the active tab, CSS-px capture, top-chrome UI is "other",
// Browser.close ends only the session.
import { execFileSync } from 'node:child_process';
import { cdp, rpc, check as chk, cleanup, finish, json, mcp, port, sleep, gone, waitFor } from './lib/smoke.mjs';

const check = (ok, label, detail) => chk(label, ok, detail);
const opened = [];
cleanup(async () => {
  for (const sessionId of opened) await mcp('close-session', { sessionId }).catch(gone);
  for (const id of ['smoke-sc-a', 'smoke-sc-b']) await mcp('delete-agent', { id }).catch(gone);
});

const ids = (infos) => infos.map((t) => t.targetId);
const evalIn = async (client, sessionId, expression) =>
  (await client.send('Runtime.evaluate', { expression, returnByValue: true }, sessionId)).result?.result?.value;

// JPEG size from the SOF0/SOF2 marker.
function jpegSize(b64) {
  const b = Buffer.from(b64, 'base64');
  for (let i = 2; i < b.length;) {
    const marker = b[i + 1], len = b.readUInt16BE(i + 2);
    if (marker === 0xc0 || marker === 0xc2) return { height: b.readUInt16BE(i + 5), width: b.readUInt16BE(i + 7) };
    i += 2 + len;
  }
  return null;
}

// Setup: two agents, one session each, one tab each.
for (const id of ['smoke-sc-a', 'smoke-sc-b']) {
  try { await mcp('delete-agent', { id }); } catch {}
  await mcp('create-agent', { id, name: id });
}
const sa = await mcp('open-session', { agent: 'smoke-sc-a' });
const sb = await mcp('open-session', { agent: 'smoke-sc-b' });
opened.push(sa.sessionId, sb.sessionId);
check(sa.cdpEndpoint?.startsWith(`ws://127.0.0.1:${port}/devtools/session/${sa.sessionId}`), 'open-session returns a session endpoint', sa.cdpEndpoint);
const ta = await mcp('allocate-tab', { sessionId: sa.sessionId, url: 'data:text/html,<title>A</title>A', width: 390, height: 844 });
const tb = await mcp('allocate-tab', { sessionId: sb.sessionId, url: 'data:text/html,<title>B</title>B' });
await sleep(1500);

// Top-chrome UI is not a page.
const list = await json('/json/list');
const topChrome = list.filter((t) => t.url.includes('.top-chrome'));
check(topChrome.every((t) => t.type !== 'page'), 'top-chrome UI is not type page', topChrome.map((t) => `${t.type} ${t.url}`).join(', '));

// Unknown session endpoint is rejected.
let rejected = false;
try { (await cdp(`ws://127.0.0.1:${port}/devtools/session/nope`)).close(); } catch { rejected = true; }
check(rejected, 'unknown session endpoint rejected');

const a = await cdp(sa.cdpEndpoint);
const targets = (await a.send('Target.getTargets')).result?.targetInfos ?? [];
check(ids(targets).includes(ta.targetId) && !ids(targets).includes(tb.targetId), 'getTargets: own tab only', `${targets.length} targets`);
check(targets.every((t) => !t.url.startsWith('chrome://')), 'getTargets: no browser UI');

const foreign = await a.send('Target.attachToTarget', { targetId: tb.targetId, flatten: true });
check(!!foreign.error, 'attachToTarget foreign rejected', foreign.error?.message);
check(!!(await a.send('Target.attachToBrowserTarget')).error, 'attachToBrowserTarget rejected');
check(!!(await a.send('Target.createBrowserContext')).error, 'createBrowserContext rejected');
check(!!(await a.send('Target.closeTarget', { targetId: tb.targetId })).error, 'closeTarget foreign rejected');

// Auto-attach (Playwright style): own targets only; foreign tabs keep running.
// Own connection: a client that auto-attached with waitForDebuggerOnStart holds new navigations
// until it disconnects (upstream behavior, even after setAutoAttach false).
const aa = await cdp(sa.cdpEndpoint);
await aa.send('Target.setDiscoverTargets', { discover: true });
await aa.send('Target.setAutoAttach', { autoAttach: true, waitForDebuggerOnStart: true, flatten: true });
await sleep(1000);
const tb2 = await mcp('allocate-tab', { sessionId: sb.sessionId, url: 'data:text/html,<title>B2</title>B2' });
await sleep(1500);
const seen = aa.events.filter((e) => e.method?.startsWith('Target.')).map((e) => e.params?.targetInfo?.targetId).filter(Boolean);
check(seen.includes(ta.targetId), 'auto-attach/discover: own tab announced');
check(!seen.includes(tb.targetId) && !seen.includes(tb2.targetId), 'auto-attach/discover: foreign tabs hidden');
const b = await cdp(sb.cdpEndpoint);
const bAttach = await b.send('Target.attachToTarget', { targetId: tb2.targetId, flatten: true });
// A stalled tab never gets its title; a slow machine only needs longer.
let b2Title;
await waitFor(async () => (b2Title = await evalIn(b, bAttach.result?.sessionId, 'document.title')) === 'B2', 15000);
check(b2Title === 'B2', 'foreign tab created during auto-attach is not stalled', `title=${b2Title}`);
aa.close();
await sleep(300);

// Viewport on the active tab (the session's first tab opened the window).
const attachA = await a.send('Target.attachToTarget', { targetId: ta.targetId, flatten: true });
const width = await evalIn(a, attachA.result?.sessionId, 'innerWidth');
check(width === 390, 'allocate-tab width applies (first tab, active)', `innerWidth=${width}`);
await mcp('set-tab-viewport', { targetId: ta.targetId, width: 500, height: 700 });
await sleep(500);
const width2 = await evalIn(a, attachA.result?.sessionId, 'innerWidth');
check(width2 === 500, 'set-tab-viewport applies to the active tab', `innerWidth=${width2}`);
const shot = (await rpc('tools/call', { name: 'capture-tab', arguments: { targetId: ta.targetId } })).body;
const size = jpegSize(shot.result?.content?.[0]?.data ?? '');
check(size?.width === 500 && size?.height === 700, 'capture-tab is the viewport in CSS px', JSON.stringify(size));

// createTarget leases a tab to the session.
const created = await a.send('Target.createTarget', { url: 'about:blank' });
const sessionsNow = (await mcp('list-sessions')).sessions;
const own = sessionsNow.find((s) => s.sessionId === sa.sessionId);
check(own?.tabs.some((t) => t.targetId === created.result?.targetId), 'createTarget leases a session tab');

// Cookies are the agent's.
await a.send('Storage.setCookies', { cookies: [{ name: 'smoke', value: 'a', domain: 'example.com', path: '/' }] });
const ca = (await a.send('Storage.getCookies')).result?.cookies ?? [];
const cb = (await b.send('Storage.getCookies')).result?.cookies ?? [];
check(ca.some((c) => c.name === 'smoke' && c.value === 'a'), 'Storage cookies: set/get in agent storage');
check(!cb.some((c) => c.name === 'smoke'), 'Storage cookies: other agent does not see them');
const recWindow = await a.send('Page.startScreenRecording', { captureArea: 'browserWindow' }, attachA.result?.sessionId);
check(recWindow.error?.message?.includes('Shuttle'), 'startScreenRecording browserWindow rejected by the filter', recWindow.error?.message);
// Own-tab recording still passes the filter (default and explicit target); stopped right away.
for (const params of [{}, { captureArea: 'target' }]) {
  const rec = await a.send('Page.startScreenRecording', params, attachA.result?.sessionId);
  check(!rec.error?.message?.includes('Shuttle'), `startScreenRecording ${params.captureArea ?? 'default'} passes the filter`, rec.error?.message ?? 'started');
  if (!rec.error) await a.send('Page.stopScreenRecording', {}, attachA.result?.sessionId);
}
const nonFlat = await a.send('Target.attachToTarget', { targetId: ta.targetId, flatten: false });
check(!!nonFlat.result?.sessionId, 'non-flattened attach to own tab', nonFlat.error?.message);
const wrap = (message, layers) => {
  let m = message;
  for (let i = 0; i < layers; i++) m = { id: 100 + i, method: 'Target.sendMessageToTarget', params: { sessionId: 'nested', message: JSON.stringify(m) } };
  return m;
};
const benign = { id: 3, method: 'Runtime.evaluate', params: { expression: '6*7', returnByValue: true } };
const okWrapped = await a.send('Target.sendMessageToTarget', { sessionId: nonFlat.result?.sessionId, message: JSON.stringify(benign) });
let inner;
for (let i = 0; i < 30 && !inner; i++) {
  inner = a.events.find((m) => m.method === 'Target.receivedMessageFromTarget' && m.params?.message?.includes('"id":3'));
  if (!inner) await new Promise((r) => setTimeout(r, 100));
}
check(!okWrapped.error && JSON.parse(inner?.params?.message ?? '{}').result?.result?.value === 42, 'benign wrapped command answered by the tab', okWrapped.error?.message ?? inner?.params?.message?.slice(0, 120));
// Envelope nesting: 3 sendMessageToTarget layers in total are inspected and passed on, 4 are refused.
const nest3 = await a.send('Target.sendMessageToTarget', { sessionId: nonFlat.result?.sessionId, message: JSON.stringify(wrap(benign, 2)) });
check(!nest3.error?.message?.includes('Shuttle'), 'nested envelopes under the cap pass the filter', nest3.error?.message ?? 'forwarded');
const nest4 = await a.send('Target.sendMessageToTarget', { sessionId: nonFlat.result?.sessionId, message: JSON.stringify(wrap(benign, 3)) });
check(nest4.error?.message?.includes('Shuttle'), 'nested envelopes over the cap refused', nest4.error?.message);
const recWrapped = await a.send('Target.sendMessageToTarget', { sessionId: nonFlat.result?.sessionId, message: JSON.stringify({ id: 1, method: 'Page.startScreenRecording', params: { captureArea: 'browserWindow' } }) });
check(recWrapped.error?.message?.includes('Shuttle'), 'startScreenRecording browserWindow via sendMessageToTarget rejected', recWrapped.error?.message ?? JSON.stringify(recWrapped.result));
// Deeper than base::JSONReader's 200 (CDP's parser takes 300): the filter must refuse, not forward.
const deep = JSON.parse('['.repeat(210) + '0' + ']'.repeat(210));
// The filter can't read the id of a message it can't parse: its error has id null.
a.ws.send(JSON.stringify({ id: 99001, method: 'Page.startScreenRecording', params: { captureArea: 'browserWindow', padding: deep }, sessionId: attachA.result?.sessionId }));
let recDeep;
for (let i = 0; i < 50 && !recDeep; i++) {
  recDeep = a.events.find((m) => m.id === null || m.id === 99001);
  if (!recDeep) await new Promise((r) => setTimeout(r, 100));
}
check(recDeep?.id === null && recDeep.error?.message?.includes('Shuttle'), 'startScreenRecording with over-deep params refused by the filter', JSON.stringify(recDeep)?.slice(0, 200));
const recDeepWrapped = await a.send('Target.sendMessageToTarget', { sessionId: nonFlat.result?.sessionId, message: JSON.stringify({ id: 2, method: 'Page.startScreenRecording', params: { captureArea: 'browserWindow', padding: deep } }) });
check(recDeepWrapped.error?.message?.includes('Shuttle'), 'over-deep wrapped command refused', recDeepWrapped.error?.message);
await a.send('Target.detachFromTarget', { sessionId: nonFlat.result?.sessionId });
const expose = await a.send('Target.exposeDevToolsProtocol', { targetId: ta.targetId });
check(expose.error?.message?.includes('Shuttle'), 'exposeDevToolsProtocol rejected', expose.error?.message);
const pageCookies = (await a.send('Network.getCookies', { urls: ['https://example.com/'] }, attachA.result?.sessionId)).result?.cookies ?? [];
check(pageCookies.some((c) => c.name === 'smoke'), 'Storage cookies: the tab sees them');

// Page endpoint of a leased tab is scoped too.
const p = await cdp(ta.cdpUrl);
const pTargets = (await p.send('Target.getTargets')).result?.targetInfos ?? [];
check(!ids(pTargets).includes(tb.targetId), 'page endpoint: foreign tabs hidden', `${pTargets.length} targets`);
check(!!(await p.send('Target.attachToTarget', { targetId: tb.targetId, flatten: true })).error, 'page endpoint: foreign attach rejected');
const pRec = await p.send('Page.startScreenRecording', { captureArea: 'browserWindow' });
check(pRec.error?.message?.includes('Shuttle'), 'page endpoint: startScreenRecording browserWindow rejected', pRec.error?.message);
p.close();

// Optional: Playwright.
if (process.env.PLAYWRIGHT_CORE) {
  const { chromium } = await import(`${process.env.PLAYWRIGHT_CORE}/index.mjs`);
  const browser = await chromium.connectOverCDP(sa.cdpEndpoint, { timeout: 15000 });
  const pages = browser.contexts()[0]?.pages() ?? [];
  check(browser.contexts().length === 1 && pages.length >= 1 && pages.every((pg) => !pg.url().includes('B')), 'playwright: one context, own pages only', pages.map((pg) => pg.url()).join(', '));
  const cookies = await browser.contexts()[0].cookies();
  check(cookies.some((c) => c.name === 'smoke'), 'playwright: context.cookies() is the agent\'s');
  const np = await browser.contexts()[0].newPage();
  await np.goto('data:text/html,<title>PW</title>pw');
  const s2 = (await mcp('list-sessions')).sessions.find((s) => s.sessionId === sa.sessionId);
  check(s2.tabs.some((t) => t.title === 'PW'), 'playwright: newPage is a session tab');
  await browser.close();
}

// Optional: agent-browser.
if (process.env.AGENT_BROWSER) {
  const env = { ...process.env, AGENT_BROWSER_SESSION: 'smoke-session-cdp' };
  const run = (...args) => execFileSync(process.env.AGENT_BROWSER, args, { env, encoding: 'utf8', timeout: 40000 });
  try {
    const tabs = run('--cdp', sa.cdpEndpoint, 'tab');
    check(!tabs.includes('B2') && !/\bB\b/.test(tabs), 'agent-browser: sees only session tabs', tabs.trim().split('\n').length + ' tabs');
    const snap = run('snapshot');
    check(snap.length > 0, 'agent-browser: snapshot works');
  } catch (e) { check(false, 'agent-browser run', e.message.split('\n')[0]); }
  try { run('close', '--all'); } catch {}
}

// Browser.close on the session endpoint ends only the session.
await a.send('Browser.close');
await sleep(1000);
const after = (await mcp('list-sessions')).sessions;
check(!after.some((s) => s.sessionId === sa.sessionId) && after.some((s) => s.sessionId === sb.sessionId), 'Browser.close ends only this session');
check(!!(await json('/json/version')).Browser, 'browser still running');

await finish();
