// Agents, sessions and storage over MCP and session CDP: node scripts/smoke-agents.mjs <port> [--after-restart]
// (run by scripts/smoke-all.sh on its own launch with --force-device-scale-factor=2, then again on the same profile).
// The point of every check: an agent works, and nothing of it is seen by another agent or by the user, or lost.
import http from 'node:http';
import { args, browserWs, cdp, check, cleanup, evaluate, finish, gone, mcp, mcpClient, skipCheck, waitFor } from './lib/smoke.mjs';

const requests = [];  // "path cookies" as the server got them
const site = http.createServer((q, r) => {
  requests.push(`${q.url} ${q.headers.cookie ?? '-'}`);
  r.setHeader('Content-Type', 'text/html');
  r.end(`<!doctype html><title>${q.url}</title><input id=i><button id=b onclick="document.title='hi '+i.value">Go</button>`);
});
// The restart run needs the same origin for the cookie; cookies ignore the port.
await new Promise((r) => site.listen(0, '127.0.0.1', r));
cleanup(() => { site.closeAllConnections(); site.close(); });
const url = (p) => `http://127.0.0.1:${site.address().port}${p}`;

const A = 'smoke-a', B = 'smoke-b', KEEP = 'smoke-keep', opened = [];
const session = async (agent) => { const s = await mcp('open-session', { agent, idleTimeoutMinutes: 0 }); opened.push(s.sessionId); return s; };
const page = async (t) => { const c = await cdp(t.cdpUrl); cleanup(() => c.close()); return c; };
const at = (c, p, sid) => waitFor(() => evaluate(c, sid, `location.pathname === '${p}' && document.readyState === 'complete'`).catch(() => false), 15000);
const STORE = 'document.cookie + "|" + (localStorage.k ?? "")';
const write = (c, v, sid) => evaluate(c, sid, `document.cookie = "c=${v}; max-age=3600"; localStorage.k = "${v}"`);

if (args[0] === '--after-restart') {
  cleanup(async () => { for (const s of opened) await mcp('close-session', { sessionId: s }).catch(gone); await mcp('delete-agent', { id: KEEP }).catch(gone); });
  const agent = (await mcp('list-agents')).agents.find((x) => x.id === KEEP);
  const s = agent && await session(KEEP);
  const c = s && await page(await mcp('allocate-tab', { sessionId: s.sessionId, url: url('/back') }));
  if (c) await at(c, '/back');
  const got = c && await evaluate(c, undefined, 'document.cookie');
  check('after a restart the agent and its login cookies are still there',
    agent?.name === 'Keeper' && /(^|; )k=1/.test(got) && /(^|; )session=1/.test(got), JSON.stringify([agent?.name, got]));
  await finish();
}

cleanup(async () => {
  for (const s of opened) await mcp('close-session', { sessionId: s }).catch(gone);
  for (const id of [A, B]) await mcp('delete-agent', { id }).catch(gone);
});
const client = await mcpClient();
const tools = (await client.list()).map((t) => t.name);
const missing = ['create-agent', 'delete-agent', 'list-agents', 'open-session', 'close-session', 'allocate-tab', 'release-tab',
  'navigate-tab', 'snapshot', 'click', 'fill', 'screenshot', 'webmcp-enable'].filter((n) => !tools.includes(n));
check('MCP answers and lists its tools', client.init.body?.result?.serverInfo?.name === 'shuttle' && !missing.length, `${tools.length} tools, missing: ${missing}`);

// The user's own login, in an ordinary tab.
const browser = await cdp(await browserWs());
const ut = (await browser.send('Target.createTarget', { url: url('/user') })).result.targetId;
const us = (await browser.send('Target.attachToTarget', { targetId: ut, flatten: true })).result.sessionId;
await at(browser, '/user', us);
await write(browser, 'user', us);

for (const id of [A, B]) await mcp('create-agent', { id, name: id });
const sa = await session(A), sb = await session(B);
const ta = await mcp('allocate-tab', { sessionId: sa.sessionId, url: url('/a'), width: 800, height: 600 });
const a = await page(ta);
check('an agent gets a working tab', await at(a, '/a'));
check("an agent doesn't see the user's cookies or localStorage", (await evaluate(a, undefined, STORE)) === '|' && requests.includes('/a -'));
await write(a, 'A');

const tb = await mcp('allocate-tab', { sessionId: sb.sessionId });  // blank start
// At once, while the blank page is still loading; then within the page.
const nav = await mcp('navigate-tab', { targetId: tb.targetId, url: url('/b') });
const hash = await mcp('navigate-tab', { targetId: tb.targetId, url: url('/b#x') });
const b = await page(tb);
check('navigate-tab answers once the page is there', nav.committed === true && nav.url === url('/b') && hash.committed === true && hash.url === url('/b#x')
  && (await evaluate(b, undefined, 'location.pathname')) === '/b', JSON.stringify([nav, hash]));
await at(b, '/b');
const [bCookie, bStore] = (await evaluate(b, undefined, STORE)).split('|');
check("cookies: another agent (blank tab) doesn't see them", bCookie === '' && requests.includes('/b -'), bCookie);
check("localStorage: another agent (blank tab) doesn't see it", bStore === '', bStore);
await write(b, 'B');
await mcp('navigate-tab', { targetId: ta.targetId, url: url('/a2') });
await at(a, '/a2');
check('a tab that started blank writes to its own agent only', (await evaluate(a, undefined, STORE)) === 'c=A|A' && (await evaluate(b, undefined, STORE)) === 'c=B|B');

// Playwright's newPage(): createTarget about:blank on the session endpoint, then Page.navigate.
const ca = await cdp(sa.cdpEndpoint);
const nt = (await ca.send('Target.createTarget', { url: 'about:blank' })).result?.targetId;
const ns = (await ca.send('Target.attachToTarget', { targetId: nt, flatten: true })).result?.sessionId;
await ca.send('Page.navigate', { url: url('/new') }, ns);
await at(ca, '/new', ns);
check("newPage() over the session endpoint uses the agent's storage", (await evaluate(ca, ns, STORE)) === 'c=A|A' && requests.includes('/new c=A'));

await a.send('Runtime.evaluate', { expression: "window.open('/popup', '_blank', 'popup,noopener')", userGesture: true });
const popup = await waitFor(async () => (await mcp('list-sessions')).sessions.find((s) => s.sessionId === sa.sessionId)?.tabs.find((t) => t.url.endsWith('/popup')), 15000);
check("a popup stays in the agent's session and storage", !!popup && await waitFor(() => requests.includes('/popup c=A'), 5000));

const muted = async () => (await mcp('list-sessions')).sessions.find((s) => s.sessionId === sa.sessionId)?.tabs.every((t) => t.audioMuted === true);
check('agent tabs are muted, also after a navigation and in popups', ta.audioMuted === true && await muted());

// Page tools (agent-browser sidecar).
const tool = (name, more) => client.call(name, { targetId: ta.targetId, ...more });
const snap = await tool('snapshot', { interactive: true });
if (/agent-browser is not installed/.test(snap.text)) skipCheck('page tools', 'no agent-browser sidecar');
else {
  const ref = snap.text.match(/button "Go".*?\bref=(e\d+)/)?.[1];
  await tool('fill', { selector: '#i', text: 'there' });
  const click = await tool('click', { selector: `@${ref}` });
  check('snapshot, fill and click work', !!ref && !click.isError && (await evaluate(a, undefined, 'document.title')) === 'hi there', `${ref} ${click.text.slice(0, 120)}`);
  const shot = async (name, more) => {
    const { body } = await client.rpc('tools/call', { name, arguments: { targetId: ta.targetId, format: 'png', ...more } });
    const png = Buffer.from(body?.result?.content?.find((p) => p.type === 'image')?.data ?? '', 'base64');
    return png.length > 24 ? `${png.readUInt32BE(16)}x${png.readUInt32BE(20)}` : 'no image';
  };
  const pageSize = () => evaluate(a, undefined, '`${innerWidth}x${innerHeight} at ${devicePixelRatio}x`');
  // In front: the window's layout gives the view the window's size, the page keeps the agent's.
  const front = async () => {
    for (const [targetId, state] of [[ut, 'visible'], [ta.targetId, 'hidden']]) {
      await browser.send('Target.activateTarget', { targetId });
      if (!await waitFor(async () => (await evaluate(browser, us, 'document.visibilityState')) === state, 5000)) sizes.push(`user tab not ${state}`);
      await new Promise((r) => setTimeout(r, 300));  // the window's layout
    }
  };
  const sizes = [await shot('screenshot')];
  await front();
  sizes.push(await shot('screenshot'));
  await front();
  sizes.push(await shot('capture-tab'));
  const clip = parseInt(await shot('screenshot', { selector: '#b' }), 10);
  if (!(clip > 0 && clip < 200)) sizes.push(`selector: ${clip} px wide`);
  await front();
  const got = `${sizes.join(', ')}, page ${await pageSize()}`;
  check("screenshots have the agent's viewport in CSS px, in the background and in front (2x display)",
    got === '800x600, 800x600, 800x600, page 800x600 at 2x', got);
}

await mcp('close-session', { sessionId: sb.sessionId });
check('close-session closes its tabs', await waitFor(async () => !(await browser.send('Target.getTargets')).result.targetInfos.some((t) => t.targetId === tb.targetId), 8000));
await mcp('delete-agent', { id: B });
await mcp('create-agent', { id: B, name: B });
const s2 = await session(B);
const b2 = await page(await mcp('allocate-tab', { sessionId: s2.sessionId, url: url('/again') }));
await at(b2, '/again');
check('delete-agent removes its data: a new agent with the same id starts empty', (await evaluate(b2, undefined, STORE)) === '|' && requests.includes('/again -'));

// For --after-restart: a persistent and a session cookie.
await mcp('create-agent', { id: KEEP, name: 'Keeper' });
const sk = await session(KEEP);
const k = await page(await mcp('allocate-tab', { sessionId: sk.sessionId, url: url('/keep') }));
await at(k, '/keep');
await evaluate(k, undefined, 'document.cookie = "k=1; max-age=3600"; document.cookie = "session=1"');
await browser.send('Target.closeTarget', { targetId: ut });
await finish();
