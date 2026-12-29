// The browser itself: pages, home tab, chrome://agents, focus, sandbox. node scripts/smoke-browser.mjs <port> [windowed]
// (run by scripts/smoke-all.sh on its own launch with --enable-automation). windowed: also checks that bringToFront
// doesn't make Shuttle the frontmost app (macOS lsappinfo, X11 xprop).
import { execSync } from 'node:child_process';
import { args, browserWs, cdp, check, cleanup, evaluate, finish, gone, json, mcp, parseFront, parseX11Active, parseX11Class, sleep, waitFor } from './lib/smoke.mjs';

const b = await cdp(await browserWs());
const targets = async () => (await b.send('Target.getTargets')).result.targetInfos;
const attach = async (targetId) => (await b.send('Target.attachToTarget', { targetId, flatten: true })).result?.sessionId;
const create = async (url, more = {}) => (await b.send('Target.createTarget', { url, ...more })).result?.targetId;
const P = 'smoke-page-';
cleanup(async () => { for (const x of (await mcp('list-agents')).agents.filter((x) => x.id.startsWith(P))) await mcp('delete-agent', { id: x.id }).catch(gone); });

// First, on the fresh browser: the home tab may still be loading (fork 100).
const home = await create('chrome://agents', { background: true });
const hs = await attach(home);
await b.send('Runtime.enable', {}, hs);
check('chrome://agents can be attached to right after the start',
  await waitFor(() => evaluate(b, hs, '!!document.querySelector("agents-app")?.shadowRoot?.querySelector("#create")').catch(() => false), 15000));

// Home tab.
const windowOf = async (targetId) => (await b.send('Browser.getWindowForTarget', { targetId })).result?.windowId;
const homes = async () => {
  const w = await windowOf(home), all = (await targets()).filter((t) => t.type === 'page' && t.url.startsWith('chrome://agents'));
  return (await Promise.all(all.map(async (t) => (await windowOf(t.targetId)) === w))).filter(Boolean).length;
};
await b.send('Target.closeTarget', { targetId: home });
await b.send('Page.close', {}, hs);
await json(`/json/close/${home}`).catch(() => {});
await sleep(1000);
check("a window has one home tab, and it can't be closed", (await homes()) === 1 && (await targets()).some((t) => t.targetId === home));
check('opening chrome://agents again switches to it', (await create('chrome://agents')) === home && (await homes()) === 1);

// Agents page.
const ui = async (js) => {
  const r = await b.send('Runtime.evaluate', { awaitPromise: true, returnByValue: true, expression: `(async () => {
    const q = (x) => document.querySelector('agents-app').shadowRoot.querySelector(x);
    const until = async (x) => { for (let i = 0; i < 100 && !q(x); i++) await new Promise((r) => setTimeout(r, 50)); return q(x); };
    const wait = (ms = 300) => new Promise((r) => setTimeout(r, ms));
    const type = (el, v) => { el.inputElement.value = v; el.inputElement.dispatchEvent(new Event('input', { bubbles: true, composed: true })); };
    ${js} })()` }, hs);
  if (r.result?.exceptionDetails) throw new Error(`agents page: ${JSON.stringify(r.result.exceptionDetails).slice(0, 300)}`);
};
await ui(`q('#create').click(); await wait(); type(q('#nameInput'), 'Smoke Page Bot'); await wait(); q('#editSave').click();`);
const bot = await waitFor(async () => (await mcp('list-agents')).agents.find((x) => x.id === `${P}bot`), 5000);
const row = `.agent[data-agent="${P}bot"]`;
await ui(`(await until('${row} .open-tab')).click(); await wait(); type(q('#urlInput'), 'http://127.0.0.1:1/bot'); await wait(); q('#openConfirm').click();`);
const own = await waitFor(async () => (await mcp('list-sessions')).sessions.find((x) => x.agent === `${P}bot` && x.tabs.length === 1), 8000);
check('agents page: create an agent and open a tab as it', bot?.name === 'Smoke Page Bot' && !!own);
await ui(`q('${row} .more').click(); await wait(); q('#menuDelete').click(); await wait(); q('#deleteConfirm').click();`);
check('agents page: delete the agent', await waitFor(async () => !(await mcp('list-agents')).agents.some((x) => x.id === `${P}bot`), 8000));

// Main pages: loaded, no error page, no exception, no console error.
const visit = async (url) => {
  const targetId = await create('about:blank', { background: true }), sid = await attach(targetId), from = b.events.length;
  await b.send('Runtime.enable', {}, sid);
  await b.send('Page.navigate', { url }, sid);
  const loaded = await waitFor(() => evaluate(b, sid, 'location.href !== "about:blank" && document.readyState === "complete"').catch(() => false), 15000);
  await sleep(1000);  // late errors
  const errors = b.events.slice(from).filter((e) => e.sessionId === sid && (e.method === 'Runtime.exceptionThrown'
    || (e.method === 'Runtime.consoleAPICalled' && e.params.type === 'error'))).map((e) => JSON.stringify(e.params.exceptionDetails ?? e.params.args).slice(0, 200));
  if (!loaded) errors.push('not loaded after 15 s');
  if (/^chrome-error:/.test(await evaluate(b, sid, 'location.href'))) errors.push('error page');
  await b.send('Target.closeTarget', { targetId });
  return errors.map((e) => `${url}: ${e}`);
};
const bad = (await Promise.all(['newtab', 'settings', 'settings/privacy', 'history', 'downloads', 'extensions', 'version'].map((x) => visit(`chrome://${x}/`)))).flat();
check('the main pages load without errors', bad.length === 0, bad.join(' | '));

const form = await create('data:text/html,<title>f</title><form><input name=u autocomplete=username><input type=password name=p></form>'), fs = await attach(form);
await waitFor(() => evaluate(b, fs, 'document.title === "f" && !!document.forms[0]').catch(() => false), 10000);
const webdriver = await evaluate(b, fs, 'navigator.webdriver');
await evaluate(b, fs, 'document.forms[0].p.focus()');
await b.send('Input.insertText', { text: 'pw' }, fs);
check('typing into a password field works', (await evaluate(b, fs, 'document.forms[0].p.value')) === 'pw');
check('navigator.webdriver is false', webdriver === false, String(webdriver));

if (args[0] === 'windowed') {
  const sh = (cmd) => execSync(cmd, { stdio: ['ignore', 'pipe', 'ignore'] }).toString();
  const front = () => { try {
    if (process.platform === 'darwin') return parseFront(sh('lsappinfo info -only name `lsappinfo front`'));
    const id = parseX11Active(sh('xprop -root _NET_ACTIVE_WINDOW'));
    return /^0x/.test(id) ? `${id} ${parseX11Class(sh(`xprop -id ${id} WM_CLASS`))}` : id;
  } catch { return '?'; } };
  const before = front();
  for (let i = 0; i < 3; i++) { await b.send('Page.bringToFront', {}, fs); await b.send('Target.activateTarget', { targetId: home }); }
  await sleep(1000);
  const after = front();
  // X11 (WSLg) focuses a new window: if Shuttle is active already, the active window must stay the same.
  check("bringToFront doesn't take the focus", after !== '?' && (after === before || !/shuttle/i.test(after)), `${before} -> ${after}`);
}
if (process.platform === 'linux') {
  const s = await attach(await create('chrome://sandbox/', { background: true }));
  const ok = await waitFor(() => evaluate(b, s, 'document.getElementById("evaluation")?.innerText === "You are adequately sandboxed."').catch(() => false), 10000);
  check('chrome://sandbox: adequately sandboxed', ok);
}
await b.send('Target.closeTarget', { targetId: form });
await finish();
