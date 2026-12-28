// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Whose tab is it? New tabs opened while an agent's tab is active: only tabs from the agent's own pages join its group.
// Tabs opened by extensions or by pages in the user's tabs stay ordinary tabs and load once, with the user's cookies.
// Usage: node scripts/test-tab-owner.mjs <Shuttle.app | binary>
// Headless, own temporary profile and port, loopback pages only. Exit: 0 passed, 1 failed.
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {fileURLToPath} from 'node:url';

let binary = process.argv[2]?.replace(/\/$/, '');
if (!binary) throw Error('usage: test-tab-owner.mjs <Shuttle.app | binary>');
if (binary.endsWith('.app')) binary = join(binary, 'Contents/MacOS', basename(binary, '.app'));
if (!existsSync(binary)) throw Error(`no such binary: ${binary}`);
const extension = fileURLToPath(new URL('../test-data/tab-owner-extension', import.meta.url));
const profile = mkdtempSync(join(tmpdir(), 'shuttle-tab-owner-'));
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const limit = (promise, ms, label) => Promise.race(
    [promise, sleep(ms).then(() => { throw Error(`timeout: ${label}`); })]);
async function until(fn, label) {
  for (let i = 0; i < 100; i++) {
    const value = await fn();
    if (value) return value;
    await sleep(100);
  }
  throw Error(`timeout: ${label}`);
}

// Responses to /held* wait for release().
const requests = [];
let held = [];
const release = () => { held.forEach(answer => answer()); held = []; };
const site = http.createServer((req, res) => {
  if (req.url === '/favicon.ico') { res.writeHead(404); return res.end(); }
  requests.push({path: req.url, method: req.method, who: /who=(\w+)/.exec(req.headers.cookie ?? '')?.[1] ?? 'none'});
  res.setHeader('content-type', 'text/html');
  const answer = () => res.end('<!doctype html><title>page</title>page');
  req.url.startsWith('/held') ? held.push(answer) : answer();
});
await new Promise(resolve => site.listen(0, '127.0.0.1', resolve));
const url = path => `http://127.0.0.1:${site.address().port}${path}`;

let failed = 0, exited = false;
const check = (name, problems) => {
  if (problems.length) failed++;
  console.log(`${problems.length ? 'FAIL' : 'ok  '} ${name}${problems.length ? `: ${problems.join('; ')}` : ''}`);
};
const args = ['--headless', `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check',
  '--remote-debugging-port=0', '--enable-automation', `--load-extension=${extension}`,
  `--disable-extensions-except=${extension}`, 'about:blank'];
if (process.platform === 'darwin') args.unshift('--use-mock-keychain');
const browser = spawn(binary, args, {stdio: 'ignore'});
browser.on('exit', () => { exited = true; });
try {
  const port = await until(() => {
    if (exited) throw Error('the browser exited during startup');
    try { return +readFileSync(join(profile, 'DevToolsActivePort'), 'utf8').split('\n')[0]; } catch { return 0; }
  }, 'debugging port');
  const base = `http://127.0.0.1:${port}`;
  const version = await until(() => fetch(`${base}/json/version`).then(r => r.json()).catch(() => null), 'CDP');
  const ws = new WebSocket(version.webSocketDebuggerUrl), pending = new Map();
  await new Promise((resolve, reject) => { ws.onopen = resolve; ws.onerror = reject; });
  ws.onmessage = ({data}) => {
    const message = JSON.parse(data), call = pending.get(message.id);
    pending.delete(message.id);
    if (call) message.error ? call.reject(Error(JSON.stringify(message.error))) : call.resolve(message.result);
  };
  let nextId = 0;
  const send = (method, params = {}, sessionId) => limit(new Promise((resolve, reject) => {
    pending.set(++nextId, {resolve, reject});
    ws.send(JSON.stringify({id: nextId, method, params, ...(sessionId && {sessionId})}));
  }), 8000, method);
  const targets = async () => (await send('Target.getTargets')).targetInfos;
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

  const worker = await until(async () => (await targets()).find(
      t => t.type === 'service_worker' && t.url.endsWith('/worker.js')), 'extension');
  const ext = await attach(worker.targetId);
  await until(() => evaluate(ext, 'typeof chrome !== "undefined" && !!chrome.tabs?.create'), 'extension APIs');
  const tabs = () => evaluate(ext, `chrome.tabs.query({}).then(tabs => tabs.sort((a, b) => a.index - b.index)
      .map(t => ({id: t.id, index: t.index, group: t.groupId, url: t.url || '', status: t.status})))`);
  const tabAt = async path => (await tabs()).find(t => t.url === url(path));

  // One tab of the user, two agents with two tabs each. The cookie `who` names the storage.
  const loaded = path => until(async () => (await tabAt(path))?.status === 'complete', path);
  const userTab = await send('Target.createTarget', {url: url('/user')});
  await loaded('/user');
  const userPage = await attach(userTab.targetId);
  await evaluate(userPage, `document.cookie = 'who=user; path=/'`);
  const agents = {}, sessions = {};
  for (const agent of ['a', 'b']) {
    await mcp('create-agent', {id: agent, name: agent});
    ({sessionId: sessions[agent]} = await mcp('open-session', {agent}));
    const {targetId} = await mcp('allocate-tab', {sessionId: sessions[agent], url: url(`/${agent}1`)});
    await loaded(`/${agent}1`);
    agents[agent] = await attach(targetId);
    await evaluate(agents[agent], `document.cookie = 'who=${agent}; path=/'`);
    await mcp('allocate-tab', {sessionId: sessions[agent], url: url(`/${agent}2`)});
    await loaded(`/${agent}2`);
  }
  const groups = {user: -1, a: (await tabAt('/a1')).group, b: (await tabAt('/b1')).group};
  if (groups.a === -1 || groups.b === -1 || groups.a === groups.b) throw Error('agent groups not set up');

  const popup = async expression => {
    await evaluate(ext, 'chrome.action.openPopup()');
    const target = await until(async () => (await targets()).find(t => t.url.endsWith('/popup.html')), 'popup');
    const session = await attach(target.targetId);
    await until(() => evaluate(session, 'document.readyState === "complete"'), 'popup page');
    // The popup may close before it answers.
    await Promise.race([evaluate(session, expression).catch(() => {}), sleep(1000)]);
  };
  const link = (path, rel = 'noopener') => `{const a = document.createElement('a'); a.href = '${url(path)}';
      a.target = '_blank'; a.rel = '${rel}'; document.body.append(a); a.click();} 1`;

  // Runs `open` with agent a's first tab active. The new tab must have committed and finished `shows` (default: the
  // case's own page), be in the group of `owner` at position `at`, and the server must have seen exactly the storages in
  // `who`, one GET each (or `requested`).
  let n = 0;
  async function expect(name, owner, at, open, {hold = false, who = [owner], shows, requested} = {}) {
    const path = `/${hold ? 'held' : 'new'}${++n}`, problems = [], wanted = shows ?? url(path);
    try {
      await evaluate(ext, `chrome.tabs.update(${(await tabAt('/a1')).id}, {active: true})`);
      const old = await tabs(), before = new Set(old.map(t => t.id));
      const last = old.findLast(t => t.group === groups.a).index;
      await open(path, await tabAt('/a1'));
      const find = async () => (await tabs()).filter(t => !before.has(t.id));
      await until(async () => (await find()).length, 'new tab');
      await sleep(800);  // Adoption would come later.
      release();
      for (let i = 0; i < 20; i++) {
        const [tab] = await find();
        if (tab?.url === wanted && tab.status === 'complete') break;
        await sleep(100);
      }
      const now = await tabs(), added = now.filter(t => !before.has(t.id)), [tab] = added;
      if (added.length !== 1) problems.push(`${added.length} new tabs`);
      if (tab?.url !== wanted || tab.status !== 'complete') {
        problems.push(`shows ${tab?.url || 'nothing'} (${tab?.status})`);
      }
      if (tab?.group !== groups[owner]) {
        problems.push(`in group of ${Object.keys(groups).find(k => groups[k] === tab?.group)}`);
      }
      const index = {'before a': (await tabAt('/a1')).index - 1, 'after a': last + 1, end: old.length}[at];
      if (index !== undefined && tab?.index !== index) problems.push(`at index ${tab?.index}, expected ${index}`);
      const seen = requests.filter(r => r.path === path).map(r => `${r.method} ${r.who}`).join();
      const expected = requested ?? who.map(w => `GET ${w}`).join();
      if (seen !== expected) problems.push(`requests [${seen}], expected [${expected}]`);
      for (const agent of ['a', 'b']) {
        const indices = now.filter(t => t.group === groups[agent]).map(t => t.index);
        if (indices.at(-1) - indices[0] !== indices.length - 1) problems.push(`group ${agent} not contiguous`);
      }
      for (const {id} of added) await evaluate(ext, `chrome.tabs.remove(${id})`);
    } catch (error) {
      problems.push(error.message);
    }
    release();
    check(name, problems);
  }
  const create = properties => evaluate(ext, `chrome.tabs.create(${JSON.stringify(properties)}).then(tab => tab.id)`);

  await expect('extension popup, window.open', 'user', 'after a', path => popup(`window.open('${url(path)}'); 1`));
  await expect('extension popup, window.open noopener', 'user', 'after a',
      path => popup(`window.open('${url(path)}', '_blank', 'noopener,noreferrer'); 1`));
  await expect('extension popup, link', 'user', 'after a', path => popup(link(path)));
  await expect('tabs.create, url only', 'user', 'end', path => create({url: url(path)}));
  await expect('tabs.create, openerTabId', 'user', 'end',
      (path, tab) => create({url: url(path), openerTabId: tab.id}));
  for (const active of [true, false]) {
    const kind = active ? 'foreground' : 'background';
    await expect(`tabs.create, index at the group's start, ${kind}`, 'user', 'before a',
        (path, tab) => create({url: url(path), index: tab.index, active}));
    await expect(`tabs.create, index inside the group, ${kind}`, 'user', 'after a',
        (path, tab) => create({url: url(path), index: tab.index + 1, active}));
    await expect(`tabs.create, index at the group's end, ${kind}`, 'user', 'after a',
        (path, tab) => create({url: url(path), index: tab.index + 2, active}));
  }
  await expect('tabs.create, index inside the group and openerTabId', 'user', 'after a',
      (path, tab) => create({url: url(path), index: tab.index + 1, openerTabId: tab.id}));
  await expect("user's page in the background, window.open", 'user', 'after a',
      path => evaluate(userPage, `window.open('${url(path)}'); 1`));
  await expect("user's page in the background, link", 'user', 'after a', path => evaluate(userPage, link(path)));
  await expect("agent's page, window.open", 'a', '', path => evaluate(agents.a, `window.open('${url(path)}'); 1`));
  await expect("agent's page, window.open noopener", 'a', '',
      path => evaluate(agents.a, `window.open('${url(path)}', '_blank', 'noopener'); 1`));
  await expect("agent's page, link", 'a', '', path => evaluate(agents.a, link(path)));
  await expect("other agent's page in the background, window.open", 'b', '',
      path => evaluate(agents.b, `window.open('${url(path)}'); 1`));
  await expect("other agent's page in the background, link", 'b', '', path => evaluate(agents.b, link(path)));

  // Putting a tab into a group on purpose hands it to the agent, which loads the page again in its storage. While the
  // tab still loads its first page (the response is held), a plain page is loaded again; a POST isn't sent again and
  // page source isn't opened as a live page.
  const group = id => evaluate(ext, `chrome.tabs.group({tabIds: ${id}, groupId: ${groups.a}})`);
  const requested = path => until(() => requests.some(r => r.path === path), `request for ${path}`);
  await expect('loaded tab put into the group', 'a', '', async path => {
    const id = await create({url: url(path)});
    await loaded(path);
    await group(id);
  }, {who: ['user', 'a']});
  await expect('loading tab put into the group', 'a', '', async path => {
    const id = await create({url: url(path)});
    await requested(path);
    await group(id);
  }, {hold: true, who: ['user', 'a']});
  await expect('loading view-source tab put into the group', 'a', '', async path => {
    const id = await create({url: `view-source:${url(path)}`});
    await requested(path);
    await group(id);
  }, {hold: true, shows: 'about:blank', requested: 'GET user'});
  await expect('loading POST put into the group', 'a', '', async path => {
    // Submitted with the user's tab active, so that the new tab starts as an ordinary tab in every version.
    await evaluate(ext, `chrome.tabs.update(${(await tabAt('/user')).id}, {active: true})`);
    const before = new Set((await tabs()).map(t => t.id));
    await evaluate(userPage, `{const f = document.createElement('form'); f.method = 'post'; f.target = '_blank';
        f.rel = 'noopener'; f.action = '${url(path)}'; document.body.append(f); f.submit();} 1`);
    await requested(path);
    await group((await tabs()).find(t => !before.has(t.id)).id);
  }, {hold: true, shows: 'about:blank', requested: 'POST user'});
  check('the browser is still running', exited ? ['it exited'] : []);
  send('Browser.close').catch(() => {});
  await until(() => exited, 'browser exit');
} catch (error) {
  failed++;
  console.log(`FAIL ${error.message}`);
} finally {
  if (!exited) browser.kill('SIGKILL');
  site.closeAllConnections();
  site.close();
  await sleep(300);
  rmSync(profile, {recursive: true, force: true});
}
console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
