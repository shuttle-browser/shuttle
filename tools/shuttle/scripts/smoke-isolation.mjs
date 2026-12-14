// Agent storage isolation across blank tabs and about:blank: node scripts/smoke-isolation.mjs <port>
// (run by scripts/smoke-all.sh). Three agents on one local site (cookie + localStorage):
//   A: blank tab (allocate-tab without url), navigates, writes its storage.
//   B: blank tab, navigates to the same site: must see nothing of A's.
//   C: url tab, writes, hops through about:blank and back: must keep its own storage.
//   A again: still only its own.
//   D, E: Playwright newPage() + goto() over each session endpoint (Target.createTarget about:blank, Page.navigate):
//   E must see nothing of D's, and D's cookie must be in D's agent storage (Storage.getCookies).
//   E's session endpoint can't Target.loadTarget a tab outside its session (160 added the command; fork 87 fix 3).
// Regression probe for blank/about:blank agent tabs landing in the default storage partition (fork commit 50; issue
// #12: 156.0.0 shared one store across every agent's newPage() tabs).
import http from 'node:http';
import { browserWs, cdp, check, cleanup, finish, gone, mcp, sleep } from './lib/smoke.mjs';

const site = http.createServer((req, res) => { res.setHeader('Content-Type', 'text/html'); res.end('<title>iso</title>'); });
await new Promise((r) => site.listen(0, '127.0.0.1', r));
cleanup(() => site.close());
const siteUrl = `http://127.0.0.1:${site.address().port}/`;

const agents = ['smoke-iso-a', 'smoke-iso-b', 'smoke-iso-c', 'smoke-iso-d', 'smoke-iso-e'];
cleanup(async () => { for (const id of agents) await mcp('delete-agent', { id }).catch(gone); });
async function evalIn(cdpUrl, expression) {
  const c = await cdp(cdpUrl);
  try { return (await c.send('Runtime.evaluate', { expression, returnByValue: true })).result?.result?.value; }
  finally { c.close(); }
}
async function tab(agent, url) {
  await mcp('create-agent', { id: agent, persistSessionCookies: false });
  const s = await mcp('open-session', { agent });
  const t = await mcp('allocate-tab', url ? { sessionId: s.sessionId, url } : { sessionId: s.sessionId });
  if (url) await sleep(800);
  return t;
}
const nav = async (t, url) => { await mcp('navigate-tab', { targetId: t.targetId, url }); await sleep(800); };
const storage = (t) => evalIn(t.cdpUrl, 'document.cookie + " | ls=" + (localStorage.getItem("k") ?? "")');
const write = (t, v) => evalIn(t.cdpUrl, `document.cookie = "c=${v}; max-age=3600"; localStorage.setItem("k", "${v}")`);
const expect = async (label, t, want) => { const got = await storage(t); check(label, got === want, JSON.stringify(got)); };

const a = await tab(agents[0]); await nav(a, siteUrl); await write(a, 'A');
await expect('A (blank start) sees its own storage', a, 'c=A | ls=A');
const b = await tab(agents[1]); await nav(b, siteUrl);
await expect('B (blank start) sees nothing of A', b, ' | ls=');
const c = await tab(agents[2], siteUrl); await write(c, 'C');
await nav(c, 'about:blank'); await nav(c, siteUrl);
await expect('C keeps its own storage after an about:blank hop', c, 'c=C | ls=C');
await expect('A unchanged', a, 'c=A | ls=A');

// newPage() over the session endpoint.
async function newPage(agent) {
  await mcp('create-agent', { id: agent, persistSessionCookies: false });
  const s = await mcp('open-session', { agent });
  const client = await cdp(s.cdpEndpoint);
  cleanup(() => client.close());
  const targetId = (await client.send('Target.createTarget', { url: 'about:blank' })).result?.targetId;
  const sid = (await client.send('Target.attachToTarget', { targetId, flatten: true })).result?.sessionId;
  await client.send('Page.navigate', { url: siteUrl }, sid);
  await sleep(800);
  const ev = async (expression) =>
    (await client.send('Runtime.evaluate', { expression, returnByValue: true }, sid)).result?.result?.value;
  return { client, ev };
}
const pageStorage = 'document.cookie + " | ls=" + (localStorage.getItem("k") ?? "")';
const d = await newPage(agents[3]), e = await newPage(agents[4]);
await d.ev('document.cookie = "c=D; max-age=3600"; localStorage.setItem("k", "D")');
const seenByE = await e.ev(pageStorage);
check('E (newPage) sees nothing of D (newPage)', seenByE === ' | ls=', JSON.stringify(seenByE));
const dCookies = (await d.client.send('Storage.getCookies')).result?.cookies ?? [];
check('D\'s newPage cookie is in D\'s agent storage', dCookies.some((x) => x.name === 'c' && x.value === 'D'),
  JSON.stringify(dCookies.map((x) => `${x.name}=${x.value}`)));
await expect('A unchanged after the newPage agents', a, 'c=A | ls=A');
// Target.loadTarget (Chromium 160) looks tabs up browser-wide: an agent session may only load its own tab, flat
// and wrapped in Target.sendMessageToTarget (non-flattened protocol). E's tab is found by a unique fragment in the
// browser's own target list: it must load; every other tab must get the ownership refusal.
const mark = `e-${Date.now()}`;
await e.ev(`location.hash = "${mark}"`);
const browser = await cdp(await browserWs());
cleanup(() => browser.close());
const tabs = (await browser.send('Target.getTargets', { filter: [{ type: 'tab' }] })).result?.targetInfos ?? [];
const own = tabs.filter((t) => t.url.endsWith(`#${mark}`));
const foreign = tabs.filter((t) => !t.url.endsWith(`#${mark}`));
const refusal = /is not a tab of this agent session/;
check('E\'s tab found once among the tab targets', own.length === 1 && foreign.length > 0,
  `${own.length} own, ${foreign.length} foreign`);
if (own.length === 1) {
  const r = await e.client.send('Target.loadTarget', { targetId: own[0].targetId });
  check('E can Target.loadTarget its own tab', !r.error, JSON.stringify(r.error ?? r.result));
}
const flat = [], wrapped = [];
// A non-flattened session on E's own page (the legacy protocol mode): wrapped commands run in the page's target
// handler with the root connection's trust.
const pageOfE = (await e.client.send('Target.getTargets')).result?.targetInfos?.find((t) => t.type === 'page');
const legacy = (await e.client.send('Target.attachToTarget', { targetId: pageOfE?.targetId, flatten: false }))
  .result?.sessionId;
check('E attaches a non-flattened session to its own page', !!legacy);
const wrap = (message) => e.client.send('Target.sendMessageToTarget', { sessionId: legacy, message });
for (const t of foreign) {
  const r = await e.client.send('Target.loadTarget', { targetId: t.targetId });
  if (!refusal.test(r.error?.message ?? '')) flat.push(`${t.targetId}: ${JSON.stringify(r.error ?? r.result)}`);
  const inner = JSON.stringify({ id: 1, method: 'Target.loadTarget', params: { targetId: t.targetId } });
  const w = await wrap(inner);
  if (!refusal.test(w.error?.message ?? '')) wrapped.push(`${t.targetId}: ${JSON.stringify(w.error ?? w.result)}`);
}
check('E\'s Target.loadTarget refused for every other tab', foreign.length > 0 && flat.length === 0, flat.join('; '));
check('...and when wrapped in Target.sendMessageToTarget', foreign.length > 0 && wrapped.length === 0,
  wrapped.join('; '));
if (own.length === 1) {
  // Wrapped on its own tab it must pass the filter and get its inner reply (Target.receivedMessageFromTarget).
  const inner = JSON.stringify({ id: 77, method: 'Target.loadTarget', params: { targetId: own[0].targetId } });
  const w = await wrap(inner);
  let reply;
  for (let i = 0; i < 40 && !reply; i++) {
    reply = e.client.events.map((m) => m.method === 'Target.receivedMessageFromTarget' && m.params?.sessionId === legacy
      && JSON.parse(m.params.message)).find((m) => m?.id === 77);
    if (!reply) await sleep(100);
  }
  check('E can Target.loadTarget its own tab wrapped', !w.error && reply && !reply.error,
    JSON.stringify(w.error ?? reply ?? 'no inner reply'));
}
const activate = JSON.stringify({ id: 3, method: 'Target.activateTarget', params: { targetId: pageOfE?.targetId } });
const act = await wrap(activate);
check('wrapped Target.activateTarget refused, even for its own tab',
  /isn't allowed inside Target.sendMessageToTarget/.test(act.error?.message ?? ''), JSON.stringify(act.error ?? act.result));
const nested = JSON.stringify({ id: 2, method: 'Target.createBrowserContext', params: {} });
const n = await wrap(nested);
check('other Target commands refused inside Target.sendMessageToTarget',
  /isn't allowed inside Target.sendMessageToTarget/.test(n.error?.message ?? ''), JSON.stringify(n.error ?? n.result));
await finish();
