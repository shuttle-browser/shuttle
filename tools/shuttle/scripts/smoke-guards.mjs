// What an agent session must not reach, and what must end with it: node scripts/smoke-guards.mjs <port> <userDataDir>
// Run by scripts/smoke-all.sh on its own launch with --shuttle-session-idle-timeout=3s.
import fs from 'node:fs';
import path from 'node:path';
import { args, browserWs, cdp, check, cleanup, finish, gone, mcp, port, rpc, sleep, waitFor } from './lib/smoke.mjs';

const udd = args[0];
if (!udd) { console.error('usage: smoke-guards.mjs <port> <userDataDir>'); process.exit(2); }
const IDS = ['smoke-ga', 'smoke-gb'], opened = [];
cleanup(async () => {
  for (const s of opened) await mcp('close-session', { sessionId: s }).catch(gone);
  for (const id of IDS) await mcp('delete-agent', { id }).catch(gone);
});
const session = async (agent, more = { idleTimeoutMinutes: 0 }) => { const s = await mcp('open-session', { agent, ...more }); opened.push(s.sessionId); return s; };
const tab = (s, t) => mcp('allocate-tab', { sessionId: s.sessionId, url: `data:text/html,<title>${t}</title>${t}` });
const browser = await cdp(await browserWs());
const exists = async (id) => (await browser.send('Target.getTargets')).result.targetInfos.some((t) => t.targetId === id);
const isOpen = async (s) => (await mcp('list-sessions')).sessions.some((x) => x.sessionId === s.sessionId);

for (const id of IDS) await mcp('create-agent', { id, name: id });
const sa = await session(IDS[0]), sb = await session(IDS[1]);
const ta = await tab(sa, 'A'), tb = await tab(sb, 'B');
const a = await cdp(sa.cdpEndpoint);
const ids = ((await a.send('Target.getTargets')).result?.targetInfos ?? []).map((t) => t.targetId);
check('a session lists only its own tabs', ids.length === 1 && ids[0] === ta.targetId, ids.join(','));
const refused = async (label, client, method, params, sid) => {
  const r = await client.send(method, params, sid);
  check(label, !!r.error, r.error?.message ?? JSON.stringify(r.result));
};
await refused("it can't attach to another session's tab", a, 'Target.attachToTarget', { targetId: tb.targetId, flatten: true });
await refused("it can't close another session's tab", a, 'Target.closeTarget', { targetId: tb.targetId });
const p = await cdp(`ws://127.0.0.1:${port}/devtools/page/${ta.targetId}`);
await refused("a page endpoint can't attach to another session's tab", p, 'Target.attachToTarget', { targetId: tb.targetId, flatten: true });
await refused("it can't attach to the browser", a, 'Target.attachToBrowserTarget');
const legacy = (await a.send('Target.attachToTarget', { targetId: ta.targetId, flatten: false })).result?.sessionId;
const wrapped = await a.send('Target.sendMessageToTarget', { sessionId: legacy,
  message: JSON.stringify({ id: 1, method: 'Target.attachToTarget', params: { targetId: tb.targetId, flatten: true } }) });
check('nor by wrapping the command in Target.sendMessageToTarget', !!legacy && !!wrapped.error, wrapped.error?.message ?? 'passed on');
check("the other session's tab is untouched", await exists(tb.targetId));

check('a foreign website gets 403 on /mcp', (await rpc('tools/list', undefined, { Origin: 'https://evil.example' })).status === 403);
check('an unknown session endpoint is refused', await cdp(`ws://127.0.0.1:${port}/devtools/session/nope`).then((c) => { c.close(); return false; }, () => true));

// What ends with what.
const c1 = await cdp(sa.cdpEndpoint);
const made = (await c1.send('Target.createTarget', { url: 'data:text/html,made' })).result?.targetId;
const existed = await exists(made);
c1.close();
check("a connection's createTarget tab closes with it, the allocate-tab tab stays",
  existed && await waitFor(async () => !(await exists(made)), 8000) && await exists(ta.targetId));
const cb = await cdp(sb.cdpEndpoint);
await cb.send('Browser.close').catch(() => {});
check('Browser.close on a session ends only that session', await waitFor(async () => !(await isOpen(sb)), 8000) && await isOpen(sa) && await exists(ta.targetId));

// Idle timeout: two sessions, one in use.
const idle = await session(IDS[0], {}), used = await session(IDS[0], {});
const ti = await tab(idle, 'idle'), tu = await tab(used, 'used');
const closed = await waitFor(async () => { await mcp('set-tab-viewport', { targetId: tu.targetId, width: 800, height: 600 }); return !(await isOpen(idle)); }, 25000, 500);
check('an idle session closes with its tab', closed && await waitFor(async () => !(await exists(ti.targetId)), 5000));
check('a session in use stays open', closed && await isOpen(used) && await exists(tu.targetId));

// A throwaway agent's storage and saved secrets go with it.
const profile = path.join(udd, 'Default');
let t;
await waitFor(async () => { try { t = await mcp('create-agent', { throwaway: true }); } catch (e) { if (!/starting up/.test(e.message)) throw e; } return t; }, 10000);
const ts = await session(t.id), tt = await tab(ts, '<p id=k>secret</p>');
const partition = path.join(profile, 'Storage', 'ext', `shuttle-${t.id}`), secrets = path.join(profile, 'shuttle', 'secrets', t.id);
await sleep(300);
const saved = await mcp('save-text', { targetId: tt.targetId, selector: '#k', name: 'k' }).then(() => fs.existsSync(secrets), (e) => e.message);
await mcp('delete-agent', { id: t.id });
check('a deleted throwaway agent leaves nothing on disk',
  fs.existsSync(profile) && saved === true && await waitFor(() => !fs.existsSync(partition) && !fs.existsSync(secrets), 8000), `save-text: ${saved}`);
await finish();
