// Shared by the test-*.mjs scripts: a local website, a headless browser with its own temporary profile and the tab
// extension (test-data/tab-owner-extension), and CDP / MCP / chrome.* calls into it. Usage of every script:
// node scripts/test-<name>.mjs <Shuttle.app | binary>. Exit: 0 passed, 1 failed, 2 usage.
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {fileURLToPath} from 'node:url';

let binary = process.argv[2]?.replace(/\/$/, '');
if (binary?.endsWith('.app')) binary = join(binary, 'Contents/MacOS', basename(binary, '.app'));
if (!binary || !existsSync(binary)) { console.error(`usage: node ${process.argv[1]} <Shuttle.app | binary>`); process.exit(2); }
const extension = fileURLToPath(new URL('../../test-data/tab-owner-extension', import.meta.url));

export const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
export async function until(fn, label) {
  for (let i = 0; i < 100; i++) {
    const value = await fn();
    if (value) return value;
    await sleep(100);
  }
  throw Error(`timeout: ${label}`);
}

// Every page request: "path who", `who` = the value of the cookie `who` (names the storage) or 'none'.
export const requests = [];
export const seen = path => requests.filter(r => r.startsWith(`${path} `));
const site = http.createServer((req, res) => {
  if (req.url === '/favicon.ico') { res.writeHead(404); return res.end(); }
  requests.push(`${req.url} ${/who=(\w+)/.exec(req.headers.cookie ?? '')?.[1] ?? 'none'}`);
  res.setHeader('content-type', 'text/html');
  res.setHeader('cache-control', 'no-store');
  res.end('<!doctype html><title>page</title><body style="height:100vh">page');
});
await new Promise(resolve => site.listen(0, '127.0.0.1', resolve));
export const url = path => `http://127.0.0.1:${site.address().port}${path}`;

let failed = 0, browser, exited = true;
export const check = (name, actual, expected) => {
  const ok = JSON.stringify(actual) === JSON.stringify(expected);
  if (!ok) failed++;
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${ok ? '' : `: ${JSON.stringify(actual)}, expected ${JSON.stringify(expected)}`}`);
};

// Runs tests ([function, ...]) one after the other, each with a fresh profile, and ends the process.
export async function run(...tests) {
  for (const test of tests) {
    const profile = mkdtempSync(join(tmpdir(), 'shuttle-test-'));
    requests.length = 0;
    try { await test(profile); }
    catch (error) { failed++; console.log(`FAIL ${test.name}: ${error.message}`); }
    if (!exited) {
      browser.kill('SIGKILL');
      await until(() => exited, 'browser exit').catch(() => {});
    }
    await sleep(300);
    rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
  }
  site.closeAllConnections();
  site.close();
  console.log(failed ? `${failed} failed` : 'all passed');
  process.exit(failed ? 1 : 0);
}

// Starts the browser on `profile` and connects to it.
export async function start(profile, ...more) {
  rmSync(join(profile, 'DevToolsActivePort'), {force: true});
  exited = false;
  // No code-sign clone: macOS can start a dev build under another run's clone, which lacks its dylibs.
  browser = spawn(binary, [...(process.platform === 'darwin' ? ['--use-mock-keychain', '--disable-features=MacAppCodeSignClone'] : ['--password-store=basic']), '--headless',
    `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', '--enable-automation',
    `--load-extension=${extension}`, `--disable-extensions-except=${extension}`, ...more], {stdio: 'ignore'});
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
      t => (!type || t.type === type) && t.url.endsWith(end)), end);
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
  const worker = await attach((await target('service_worker', '/worker.js')).targetId);
  const ext = expression => evaluate(worker, expression);
  await until(() => ext('typeof chrome !== "undefined" && !!chrome.tabs?.create'), 'extension APIs');
  const tabs = () => ext(`chrome.tabs.query({}).then(tabs => tabs.sort((a, b) => a.index - b.index).map(t => (
      {id: t.id, index: t.index, group: t.groupId, url: t.url || '', pinned: t.pinned, status: t.status})))`);
  const loaded = path => until(async () => (await tabs()).find(t => t.url === url(path) && t.status === 'complete'), path);
  // A tab of the user / of an agent with the cookie who=<name>; returns {page (CDP session), targetId, sessionId}.
  const cookie = (page, who) => evaluate(page, `document.cookie = 'who=${who}; path=/; max-age=9999'`);
  const userTab = async path => {
    const {targetId} = await send('Target.createTarget', {url: url(path)});
    await loaded(path);
    const page = await attach(targetId);
    await cookie(page, 'user');
    return {page, targetId};
  };
  const agentTab = async (agent, path, params = {id: agent, name: agent}) => {
    const {id} = await until(() => mcp('create-agent', params).catch(e => { if (!/starting up/.test(e.message)) throw e; }), 'create-agent');
    const {sessionId} = await mcp('open-session', {agent: id});
    const {targetId} = await mcp('allocate-tab', {sessionId, url: url(path)});
    await loaded(path);
    const page = await attach(targetId);
    await cookie(page, agent);
    return {id, page, targetId, sessionId};
  };
  const quit = async () => {
    send('Browser.close').catch(() => {});
    await until(() => exited, 'browser exit');
    if (browser.exitCode !== 0) throw Error(`the browser ended with ${browser.exitCode ?? browser.signalCode}`);
  };
  return {send, events, target, attach, evaluate, mcp, ext, tabs, loaded, userTab, agentTab, quit};
}
