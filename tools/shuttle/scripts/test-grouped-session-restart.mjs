// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Own a disposable browser and restart with a grouped agent tab still open.
// Usage: node test-grouped-session-restart.mjs <candidate> [--native]
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {mkdtemp, open, readFile, rm} from 'node:fs/promises';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {setTimeout as sleep} from 'node:timers/promises';

assert.ok(process.argv.length === 3 ||
          (process.argv.length === 4 && process.argv[3] === '--native'));
const binary = resolve(process.argv[2]);
const temp = await mkdtemp(join(tmpdir(), 'shuttle-grouped-restart-'));
const profile = join(temp, 'profile');
const log = await open(join(temp, 'browser.log'), 'w');
const display = process.argv[3] === '--native'
  ? ['--ozone-platform=headless', '--disable-gpu', '--in-process-gpu', '--ozone-override-screen-size=2200,1400']
  : ['--headless'];
let requests = 0;
const site = http.createServer((req, res) => {
  if (req.url === '/grouped-restart') ++requests;
  res.setHeader('Cache-Control', 'no-store');
  res.end('<title>Grouped restart regression</title>');
});
await new Promise(ok => site.listen(0, '127.0.0.1', ok));
const url = `http://127.0.0.1:${site.address().port}/grouped-restart`;
let browser;
let socket;
let passed = false;
const pending = new Map();
let nextId = 0;
async function until(fn, label) {
  for (let i = 0; i < 100; ++i) {
    const value = await fn();
    if (value) return value;
    assert.equal(browser.exitCode, null, 'owned browser remains alive');
    assert.equal(browser.signalCode, null, 'owned browser has no fatal signal');
    await sleep(100);
  }
  throw Error('timeout: ' + label);
}
async function launch(restoring = false) {
  browser = spawn(binary, [...display, '--remote-debugging-port=0',
    `--user-data-dir=${profile}`, '--window-size=1200,900', '--enable-automation', '--no-first-run',
    '--no-default-browser-check', '--disable-background-networking',
    '--password-store=basic', ...(restoring ? ['--restore-last-session'] : ['about:blank']),
  ], {stdio: ['ignore', log.fd, log.fd]});
  let launchError;
  browser.on('error', error => {launchError = error;});
  const port = await until(async () => {
    if (launchError) throw launchError;
    try {return (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0];}
    catch {return false;}
  }, 'owned debugging port');
  const base = `http://127.0.0.1:${port}`;
  const info = await (await fetch(base + '/json/version')).json();
  socket = new WebSocket(info.webSocketDebuggerUrl);
  socket.onmessage = event => {
    const response = JSON.parse(event.data);
    const task = pending.get(response.id);
    if (!task) return;
    pending.delete(response.id);
    clearTimeout(task.timer);
    response.error ? task.fail(Error(JSON.stringify(response.error))) : task.ok(response.result);
  };
  await Promise.race([once(socket, 'open'), sleep(10000).then(() => {throw Error('connect timeout');})]);
  const command = await send('Browser.getBrowserCommandLine');
  assert.ok(command.arguments.includes(`--user-data-dir=${profile}`));
  return base;
}
function send(method, params = {}) {
  return new Promise((ok, fail) => {
    const id = ++nextId;
    const timer = setTimeout(() => {pending.delete(id); fail(Error(method + ' timeout'));}, 10000);
    pending.set(id, {ok, fail, timer});
    socket.send(JSON.stringify({id, method, params}));
  });
}
async function close() {
  const exited = once(browser, 'exit');
  await send('Browser.close').catch(() => {});
  await Promise.race([exited, sleep(10000).then(() => {throw Error('close timeout');})]);
  assert.equal(browser.exitCode, 0);
  socket.close();
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
}
try {
  const base = await launch();
  const mcp = async (name, args) => {
    const response = await (await fetch(base + '/mcp', {
      method: 'POST', signal: AbortSignal.timeout(10000),
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({jsonrpc: '2.0', id: ++nextId, method: 'tools/call', params: {name, arguments: args}}),
    })).json();
    assert.equal(response.error, undefined);
    assert.notEqual(response.result.isError, true);
    return response.result.structuredContent;
  };
  await mcp('create-agent', {id: 'grouped-restart'});
  const session = await mcp('open-session', {agent: 'grouped-restart', idleTimeoutMinutes: 0});
  await mcp('allocate-tab', {sessionId: session.sessionId, url});
  await until(() => requests === 1, 'initial grouped page');
  await until(async () => (await send('Target.getTargets')).targetInfos.some(
    t => t.url === url && t.title === 'Grouped restart regression'), 'committed grouped page');
  await close();
  await launch(true);
  await until(async () => (await send('Target.getTargets')).targetInfos.some(t => t.url === url), 'restored page');
  // Exercise the asynchronous metadata reconstruction before claiming survival.
  await sleep(1000);
  assert.equal(browser.exitCode, null);
  assert.equal(browser.signalCode, null);
  await close();
  passed = true;
  console.log('PASS grouped agent session restarts and closes cleanly');
} finally {
  for (const task of pending.values()) clearTimeout(task.timer);
  socket?.close();
  if (browser && browser.exitCode === null && browser.signalCode === null) {
    const exited = once(browser, 'exit');
    browser.kill('SIGTERM');
    await Promise.race([exited, sleep(5000)]);
    if (browser.exitCode === null && browser.signalCode === null) {
      browser.kill('SIGKILL');
      await exited;
    }
  }
  site.closeAllConnections();
  await new Promise(ok => site.close(ok));
  await log.close();
  if (passed) await rm(temp, {recursive: true});
  else console.error('Failure evidence: ' + temp);
}
