// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {mkdtemp, open, readFile, rm} from 'node:fs/promises';
import http from 'node:http';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {setTimeout as sleep} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';

export async function until(fn, label) {
  for (let i = 0; i < 100; ++i) {
    const value = await fn();
    if (value) return value;
    await sleep(100);
  }
  throw Error(`timeout: ${label}`);
}

export async function withBrowser(test) {
  assert.equal(process.argv.length, 3, 'supply the built candidate binary');
  const binary = resolve(process.argv[2]);
  const temp = await mkdtemp(join(tmpdir(), 'shuttle-integration-'));
  const profile = join(temp, 'profile');
  const extension = fileURLToPath(new URL('../../test-data/extension-policy/', import.meta.url));
  const log = await open(join(temp, 'browser.log'), 'w');
  const requests = [];
  const site = http.createServer((req, res) => {
    requests.push({path: req.url, headers: req.headers});
    res.setHeader('Content-Type', 'text/html');
    res.setHeader('Cache-Control', 'no-store');
    if (req.url.startsWith('/redirect/')) {
      res.writeHead(302, {Location: req.url.replace('/redirect/', '/final/')});
      res.end();
      return;
    }
    res.end('<script>window.atStart=true;</script><title>Local integration test</title>');
  });
  let browser;
  let ws;
  let passed = false;
  const pending = new Map();
  const tasks = new Set();
  const errors = [];
  let observer;
  try {
    await new Promise((ok, fail) => {
      site.once('error', fail);
      site.listen(0, '127.0.0.1', ok);
    });
    const url = path => `http://127.0.0.1:${site.address().port}${path}`;
    browser = spawn(binary, [
      ...(process.env.SHUTTLE_TEST_NATIVE === '1'
        ? ['--ozone-platform=headless', '--disable-gpu', '--in-process-gpu']
        : ['--headless']), '--remote-debugging-port=0', `--user-data-dir=${profile}`,
      '--enable-automation', '--no-first-run', '--no-default-browser-check',
      '--disable-background-networking', '--password-store=basic',
      `--load-extension=${extension}`, `--disable-extensions-except=${extension}`,
      'about:blank',
    ], {stdio: ['ignore', log.fd, log.fd]});
    let launchError;
    browser.on('error', error => {launchError = error;});
    const port = await until(async () => {
      if (launchError) throw launchError;
      assert.equal(browser.exitCode, null, 'owned browser remains alive');
      assert.equal(browser.signalCode, null, 'owned browser did not crash');
      try {
        const value = (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0];
        return /^\d+$/.test(value) ? value : false;
      } catch {return false;}
    }, 'owned debugging port');
    const base = `http://127.0.0.1:${port}`;
    const info = await (await fetch(base + '/json/version')).json();
    ws = new WebSocket(info.webSocketDebuggerUrl);
    let nextId = 0;
    const send = (method, params = {}, sessionId) => new Promise((ok, fail) => {
      const id = ++nextId;
      const timer = setTimeout(() => {pending.delete(id); fail(Error(`timeout: ${method}`));}, 10000);
      pending.set(id, {ok, fail, timer});
      ws.send(JSON.stringify({id, method, params, ...(sessionId ? {sessionId} : {})}));
    });
    ws.onmessage = event => {
      const message = JSON.parse(event.data);
      const task = pending.get(message.id);
      if (task) {
        pending.delete(message.id);
        clearTimeout(task.timer);
        message.error ? task.fail(Error(JSON.stringify(message.error))) : task.ok(message.result);
      } else if (observer && message.method) {
        const work = Promise.resolve().then(() => observer(message));
        tasks.add(work);
        work.catch(error => errors.push(error)).finally(() => tasks.delete(work));
      }
    };
    await Promise.race([once(ws, 'open'), sleep(10000).then(() => {throw Error('WebSocket timeout');})]);
    const command = await send('Browser.getBrowserCommandLine');
    assert.ok(command.arguments.includes(`--user-data-dir=${profile}`), 'verify ownership before mutations');
    const attach = async targetId => (await send('Target.attachToTarget', {targetId, flatten: true})).sessionId;
    const evaluate = async (sessionId, expression) => {
      const result = await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true}, sessionId);
      assert.equal(result.exceptionDetails, undefined, expression);
      return result.result.value;
    };
    const mcp = async (name, args = {}, allowError = false) => {
      const result = await (await fetch(base + '/mcp', {
        method: 'POST', signal: AbortSignal.timeout(10000),
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify({jsonrpc: '2.0', id: ++nextId, method: 'tools/call', params: {name, arguments: args}}),
      })).json();
      if (allowError) return result;
      assert.equal(result.error, undefined);
      assert.notEqual(result.result.isError, true);
      return result.result.structuredContent;
    };
    const target = await until(async () => (await send('Target.getTargets')).targetInfos.find(
      item => item.type === 'service_worker' && item.url.startsWith('chrome-extension://')), 'synthetic extension');
    const extensionId = new URL(target.url).host;
    const page = await send('Target.createTarget', {url: `chrome-extension://${extensionId}/probe.html`});
    const extensionSession = await attach(page.targetId);
    const ext = expression => evaluate(extensionSession, expression);
    await until(() => ext('typeof chrome.tabs?.create === "function"'), 'extension control');
    await test({send, attach, evaluate, mcp, ext, extensionId, url, requests,
      onEvent(fn) {observer = fn;}});
    await Promise.all([...tasks]);
    if (errors.length) throw errors[0];
    const exited = once(browser, 'exit');
    await send('Browser.close');
    await Promise.race([exited, sleep(10000).then(() => {throw Error('browser exit timeout');})]);
    assert.equal(browser.exitCode, 0);
    passed = true;
  } finally {
    for (const task of pending.values()) clearTimeout(task.timer);
    ws?.close();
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
    if (site.listening) await new Promise(ok => site.close(ok));
    await log.close();
    if (passed) await rm(temp, {recursive: true, force: true});
    else console.error(`Failure evidence: ${temp}`);
  }
}
