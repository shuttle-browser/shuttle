// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// delete-agent must answer right after a start too. Chromium holds best-effort tasks back until the startup counts as
// complete; with a visible page that never finishes loading that takes 3 minutes, and deleting waited as long.
// Usage: node scripts/test-delete-agent.mjs <Shuttle.app | binary>
// Headless, own temporary profile and port, loopback pages only. Exit: 0 passed, 1 failed.
import {spawn} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';

let binary = process.argv[2]?.replace(/\/$/, '');
if (!binary) throw Error('usage: test-delete-agent.mjs <Shuttle.app | binary>');
if (binary.endsWith('.app')) binary = join(binary, 'Contents/MacOS', basename(binary, '.app'));
if (!existsSync(binary)) throw Error(`no such binary: ${binary}`);
const LIMIT_MS = 10000;
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
async function until(fn, label) {
  for (let i = 0; i < 300; i++) {
    const value = await fn();
    if (value) return value;
    await sleep(100);
  }
  throw Error(`timeout: ${label}`);
}
let failed = 0;
const check = (name, ok, detail = '') => {
  if (!ok) failed++;
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${detail && `: ${detail}`}`);
};

// /slow doesn't finish loading: its script gets no answer until release().
const held = [];
const release = () => { for (const res of held.splice(0)) res.end(); };
const site = http.createServer((req, res) => {
  if (req.url === '/never.js') return held.push(res);
  res.setHeader('content-type', 'text/html');
  res.end(req.url === '/slow' ? '<!doctype html><h1>slow</h1><script src="/never.js"></script>' : '<!doctype html><h1>page</h1>');
});
await new Promise(resolve => site.listen(0, '127.0.0.1', resolve));
const url = path => `http://127.0.0.1:${site.address().port}${path}`;

const profile = mkdtempSync(join(tmpdir(), 'shuttle-delete-agent-'));
const browser = spawn(binary, [process.platform === 'darwin' ? '--use-mock-keychain' : '--password-store=basic', '--headless',
  `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', url('/slow')],
  {stdio: 'ignore'});
let exited = false;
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
  ws.onmessage = ({data}) => { const message = JSON.parse(data); pending.get(message.id)?.(message); };
  ws.onclose = () => { for (const answer of pending.values()) answer({error: 'the CDP connection closed'}); };
  let nextId = 0;
  const send = (method, params = {}) => new Promise(resolve => {
    pending.set(++nextId, resolve);
    ws.send(JSON.stringify({id: nextId, method, params}));
  });
  // Chromium records this histogram once, when the startup counts as complete.
  const METRIC = 'Startup.BrowserStartupCompleteReason';
  const startupComplete = async () => {
    const message = await Promise.race([send('Browser.getHistograms', {query: METRIC}), sleep(LIMIT_MS)]);
    const list = message?.result?.histograms;
    if (!Array.isArray(list)) throw Error(`Browser.getHistograms: ${JSON.stringify(message?.error ?? 'no answer')}`);
    return list.some(({name}) => name === METRIC);
  };
  const mcp = async (name, params = {}) => {
    const {result, error} = await (await fetch(`${base}/mcp`, {
      method: 'POST', headers: {'content-type': 'application/json'},
      body: JSON.stringify({jsonrpc: '2.0', id: 1, method: 'tools/call', params: {name, arguments: params}}),
    })).json();
    if (error || result.isError) throw Error(`${name}: ${JSON.stringify(error ?? result)}`);
    return result.structuredContent ?? JSON.parse(result.content[0].text);
  };
  const open = async agent => {
    const {sessionId} = await mcp('open-session', {agent});
    const {targetId} = await mcp('allocate-tab', {sessionId, url: url('/page')});
    await mcp('wait-for', {targetId, selector: 'h1'});
    return targetId;
  };
  const remove = async (name, id) => {
    const start = Date.now();
    const answer = await Promise.race([mcp('delete-agent', {id}), sleep(LIMIT_MS)]);
    check(name, answer?.deleted === true, answer ? `${Date.now() - start} ms` : `no answer in ${LIMIT_MS / 1000} s`);
    return !!answer;
  };

  for (const id of ['unused', 'used']) await mcp('create-agent', {id, name: id});
  const targetId = await open('used');
  const stored = await mcp('eval', {targetId,
    script: `document.cookie = 'who=used; max-age=86400'; localStorage.who = 'used'; document.cookie + '|' + localStorage.who`});
  check('the agent has a cookie and localStorage', stored === 'who=used|used', JSON.stringify(stored));
  check('the startup is not complete (else this test shows nothing)', !await startupComplete());
  await remove('an agent without data is deleted at once', 'unused');
  if (await remove('an agent with an open tab and data is deleted at once', 'used')) {
    await mcp('create-agent', {id: 'used', name: 'used'});
    const left = await mcp('eval', {targetId: await open('used'), script: `document.cookie + '|' + (localStorage.who ?? '')`});
    check('a new agent with the same id starts empty', left === '|', JSON.stringify(left));
  }
  check('the startup is still not complete', !await startupComplete());
  // Control: the page held the startup back, and the metric is the right one.
  release();
  const complete = await until(startupComplete, 'the startup completes once the page has loaded').catch(error => error);
  check('the startup completes once the page has loaded', complete === true, complete === true ? '' : complete.message);
  send('Browser.close');
  await until(() => exited, 'the browser closes');
} catch (error) {
  check('the test ran', false, error.message);
} finally {
  if (!exited) { browser.kill('SIGKILL'); await sleep(500); }
  site.closeAllConnections();
  site.close();
  rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
}
console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
