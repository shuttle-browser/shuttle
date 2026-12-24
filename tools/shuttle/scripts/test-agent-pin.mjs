// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// An agent's tab must not come back as the user's after a restart:
// - pinned: pinning hands the tab to the user and closes the agent's tab, but the page can keep that one open ("Leave
//   page?", cancelled). The browser saves pinned tabs as plain URLs, so a saved agent pin would open with the user's
//   cookies. The user's own pins must still come back.
// - discarded (unloaded to free memory): the empty tab must still count as the agent's when the session is saved.
// Usage: node scripts/test-agent-pin.mjs <Shuttle.app | binary>
// Headless, own temporary profile and port, loopback pages only. Exit: 0 passed, 1 failed.
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {fileURLToPath} from 'node:url';

let binary = process.argv[2]?.replace(/\/$/, '');
if (!binary) throw Error('usage: test-agent-pin.mjs <Shuttle.app | binary>');
if (binary.endsWith('.app')) binary = join(binary, 'Contents/MacOS', basename(binary, '.app'));
if (!existsSync(binary)) throw Error(`no such binary: ${binary}`);
const extension = fileURLToPath(new URL('../test-data/tab-owner-extension', import.meta.url));
let profile;
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
async function until(fn, label) {
  for (let i = 0; i < 100; i++) {
    const value = await fn();
    if (value) return value;
    await sleep(100);
  }
  throw Error(`timeout: ${label}`);
}

let requests = [];
const site = http.createServer((req, res) => {
  if (req.url === '/favicon.ico') { res.writeHead(404); return res.end(); }
  requests.push(`${req.url} ${/who=(\w+)/.exec(req.headers.cookie ?? '')?.[1] ?? 'none'}`);
  res.setHeader('content-type', 'text/html');
  res.setHeader('cache-control', 'no-store');
  res.end('<!doctype html><title>page</title><body style="height:100vh">page');
});
await new Promise(resolve => site.listen(0, '127.0.0.1', resolve));
const url = path => `http://127.0.0.1:${site.address().port}${path}`;

let failed = 0, browser, exited = true;
const check = (name, actual, expected) => {
  const ok = JSON.stringify(actual) === JSON.stringify(expected);
  if (!ok) failed++;
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${ok ? '' : `: ${JSON.stringify(actual)}, expected ${JSON.stringify(expected)}`}`);
};

// Starts the browser on `path` and connects to it.
async function start(path, ...switches) {
  rmSync(join(profile, 'DevToolsActivePort'), {force: true});
  const args = ['--headless', `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check',
    '--remote-debugging-port=0', '--enable-automation', `--load-extension=${extension}`,
    `--disable-extensions-except=${extension}`, ...switches, url(path)];
  args.unshift(process.platform === 'darwin' ? '--use-mock-keychain' : '--password-store=basic');
  exited = false;
  browser = spawn(binary, args, {stdio: 'ignore'});
  browser.on('exit', () => { exited = true; });
  const port = await until(() => {
    if (exited) throw Error('the browser exited during startup');
    try { return +readFileSync(join(profile, 'DevToolsActivePort'), 'utf8').split('\n')[0]; } catch { return 0; }
  }, 'debugging port');
  const base = `http://127.0.0.1:${port}`;
  const version = await until(() => fetch(`${base}/json/version`).then(r => r.json()).catch(() => null), 'CDP');
  const ws = new WebSocket(version.webSocketDebuggerUrl), pending = new Map(), events = [];
  await new Promise((resolve, reject) => { ws.onopen = resolve; ws.onerror = reject; });
  ws.onmessage = ({data}) => {
    const message = JSON.parse(data), call = pending.get(message.id);
    if (message.method) events.push(message);
    pending.delete(message.id);
    if (call) message.error ? call.reject(Error(JSON.stringify(message.error))) : call.resolve(message.result);
  };
  let nextId = 0;
  const send = (method, params = {}, sessionId) => Promise.race([
    new Promise((resolve, reject) => {
      pending.set(++nextId, {resolve, reject});
      ws.send(JSON.stringify({id: nextId, method, params, ...(sessionId && {sessionId})}));
    }),
    sleep(8000).then(() => { throw Error(`timeout: ${method}`); }),
  ]);
  const target = (type, end) => until(async () => (await send('Target.getTargets')).targetInfos.find(
      t => t.type === type && t.url.endsWith(end)), end);
  const attach = async targetId => (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
  const evaluate = async (session, expression) => {
    const result = await send('Runtime.evaluate',
        {expression, awaitPromise: true, returnByValue: true, userGesture: true}, session);
    if (result.exceptionDetails) throw Error(JSON.stringify(result.exceptionDetails).slice(0, 300));
    return result.result.value;
  };
  const mcp = async (name, params = {}) => {
    const {result, error} = await (await fetch(`${base}/mcp`, {
      method: 'POST', headers: {'content-type': 'application/json'},
      body: JSON.stringify({jsonrpc: '2.0', id: 1, method: 'tools/call', params: {name, arguments: params}}),
    })).json();
    if (error || result.isError) throw Error(`${name}: ${JSON.stringify(error ?? result)}`);
    return result.structuredContent;
  };
  const ext = await attach((await target('service_worker', '/worker.js')).targetId);
  await until(() => evaluate(ext, 'typeof chrome !== "undefined" && !!chrome.tabs?.create'), 'extension APIs');
  const tabs = () => evaluate(ext,
      'chrome.tabs.query({}).then(tabs => tabs.map(t => ({id: t.id, url: t.url, pinned: t.pinned, status: t.status})))');
  const loaded = path => until(
      async () => (await tabs()).find(t => t.url === url(path) && t.status === 'complete'), path);
  const pin = async path => {
    const {id} = await loaded(path);
    await evaluate(ext, `chrome.tabs.update(${id}, {pinned: true}).then(tab => tab.pinned)`);
    return id;
  };
  const activate = id => evaluate(ext, `chrome.tabs.update(${id}, {active: true}).then(() => 1)`);
  // Unloads a background tab. The tab may get a new id.
  const discard = async id => {
    await activate((await loaded('/user')).id);
    return evaluate(ext, `chrome.tabs.discard(${id}).then(tab => tab && {id: tab.id, discarded: tab.discarded, pinned: tab.pinned})`);
  };
  const quit = async () => {
    send('Browser.close').catch(() => {});
    await until(() => exited, 'browser exit');
  };
  return {send, events, target, attach, evaluate, mcp, tabs, loaded, pin, activate, discard, quit};
}

// The URLs of the pinned tabs the browser saved at exit.
function savedPins() {
  for (const file of ['Preferences', 'Secure Preferences']) {
    const pins = JSON.parse(readFileSync(join(profile, 'Default', file), 'utf8')).pinned_tabs;
    if (pins) return pins.map(pin => new URL(pin.url).pathname);
  }
  return [];
}
const seen = path => requests.filter(r => r.startsWith(`${path} `));

// Starts with a tab of the user and one of an agent at /agent. The cookie `who` names the storage.
async function setUp() {
  const b = await start('/user');
  await b.loaded('/user');
  const user = await b.attach((await b.target('page', '/user')).targetId);
  await b.evaluate(user, `document.cookie = 'who=user; path=/; max-age=9999'`);
  await b.mcp('create-agent', {id: 'pin', name: 'Pin'});
  const {sessionId} = await b.mcp('open-session', {agent: 'pin'});
  const {targetId} = await b.mcp('allocate-tab', {sessionId, url: url('/agent')});
  await b.loaded('/agent');
  const page = await b.attach(targetId);
  await b.evaluate(page, `document.cookie = 'who=agent; path=/; max-age=9999'`);
  return {b, page};
}

async function testPin(discarded) {
  let {b, page} = await setUp();
  await b.send('Target.createTarget', {url: url('/user-pin1')});
  await b.pin('/user-pin1');
  await b.send('Page.enable', {}, page);
  await b.evaluate(page, `addEventListener('beforeunload', event => event.preventDefault()); 1`);
  // The prompt needs a real click on the page first.
  await b.activate((await b.loaded('/agent')).id);
  for (const type of ['mousePressed', 'mouseReleased']) {
    await b.send('Input.dispatchMouseEvent', {type, x: 50, y: 50, button: 'left', clickCount: 1}, page);
  }
  const id = await b.pin('/agent');
  const prompt = await until(() => b.events.find(e => e.method === 'Page.javascriptDialogOpening'), 'leave prompt');
  check('pinning asks to leave the page', prompt.params.type, 'beforeunload');
  await b.send('Page.handleJavaScriptDialog', {accept: false}, page);
  await sleep(1500);
  // After the agent's pin, so that it is saved only if the list goes on behind that one.
  await b.send('Target.createTarget', {url: url('/user-pin2')});
  await b.pin('/user-pin2');
  // Without this state the restart below proves nothing.
  check("the agent's tab stays open", await b.evaluate(page, 'document.cookie'), 'who=agent');
  check('all three are pinned, in this order', (await b.tabs()).filter(t => t.pinned && t.url.startsWith(url('/')))
      .map(t => t.id === id ? 'agent' : new URL(t.url).pathname), ['/user-pin1', 'agent', '/user-pin2']);
  if (discarded) {
    const tab = await b.discard(id);
    check("the agent's tab is discarded and still pinned", [tab?.discarded, tab?.pinned], [true, true]);
  }
  await b.quit();
  check("only the user's pins are saved", savedPins(), ['/user-pin1', '/user-pin2']);

  requests = [];
  b = await start('/link');
  await b.loaded('/link');
  for (const path of ['/user-pin1', '/user-pin2']) await b.loaded(path).catch(() => {});
  await sleep(1000);
  check("restart: the user's pins come back as the user's",
      [...seen('/user-pin1'), ...seen('/user-pin2')], ['/user-pin1 user', '/user-pin2 user']);
  check("restart: the agent's page isn't requested", seen('/agent'), []);
  check("restart: no tab shows the agent's page", (await b.tabs()).filter(t => t.url === url('/agent')).length, 0);
  await b.quit();
}

async function testDiscard(restart) {
  let {b} = await setUp();
  const tab = await b.discard((await b.loaded('/agent')).id);
  check("the agent's tab is discarded", tab?.discarded, true);
  requests = [];
  if (restart) {
    await b.quit();
    b = await start('/link', '--restore-last-session');
    await b.loaded('/link');
  }
  const again = await until(async () => (await b.tabs()).find(t => t.url === url('/agent')), "the agent's tab");
  await b.activate(again.id);
  await b.loaded('/agent');
  check("the page loads again with the agent's cookies", seen('/agent'), ['/agent agent']);
  await b.quit();
}

for (const [name, test] of [
  ['pinned agent tab', () => testPin(false)],
  ['pinned and discarded agent tab', () => testPin(true)],
  ['discarded agent tab, activated', () => testDiscard(false)],
  ['discarded agent tab, session restored', () => testDiscard(true)],
]) {
  console.log(`${name}:`);
  profile = mkdtempSync(join(tmpdir(), 'shuttle-agent-pin-'));
  requests = [];
  try {
    await test();
  } catch (error) {
    failed++;
    console.log(`FAIL ${error.message}`);
  } finally {
    if (!exited) {
      browser.kill('SIGKILL');
      await until(() => exited, 'browser exit').catch(() => {});
    }
    await sleep(300);
    rmSync(profile, {recursive: true, force: true});
  }
}
site.closeAllConnections();
site.close();
console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
