// Startup window (fork commit 92): node scripts/test-launch-window.mjs <Shuttle.app | Linux binary> [part of a case name]
// A person's launch (`open`, a terminal, the Linux desktop entry) opens chrome://agents; a program's launch stays
// windowless; a restart from the settings page brings the tabs back and keeps the selected one, twice in a row; Exit
// ends the process. Linux: X11 (DISPLAY, default :0).
// Opens visible windows for a few seconds. Every case has its own temporary profile; a running Shuttle is not touched.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const mac = process.platform === 'darwin';
const app = path.resolve(process.argv[2] ?? '');
const bin = mac ? path.join(app, 'Contents/MacOS', path.basename(app, '.app')) : app;
if (!process.argv[2] || !fs.existsSync(bin)) { console.error('usage: test-launch-window.mjs <Shuttle.app | Linux binary> [case]'); process.exit(2); }
if (!mac) process.env.DISPLAY ??= ':0';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const site = http.createServer((_, res) => { res.setHeader('content-type', 'text/html'); res.end('<title>link</title>'); });
await new Promise((r) => site.listen(0, '127.0.0.1', r));
const link = `http://127.0.0.1:${site.address().port}/link`;

const open = (flags, extra = [], urls = []) => (args) => spawn('open', [...flags, '-n', '-a', app, ...urls, '--args', ...args, ...extra], { stdio: 'ignore' });
const direct = (...extra) => (args) => spawn(bin, [...args, ...extra], { stdio: 'ignore' });
// Linux: the sleep keeps the terminal open across a restart, as a shell would.
const terminal = (args) => mac ? spawn('script', ['-q', '/dev/null', bin, ...args], { stdio: 'ignore' })
  : spawn('script', ['-qec', `${[bin, ...args].map((a) => `'${a}'`).join(' ')}; sleep 60`, '/dev/null'], { stdio: ['pipe', 'ignore', 'ignore'] });
const AGENTS = 'chrome://agents/';
const HELP = 'chrome://settings/help';
const pages = async (port) => (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).filter((t) => t.type === 'page');
const evaluate = (t, expression) => new Promise((resolve) => {
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  const done = (v) => { clearTimeout(timer); ws.close(); resolve(v); };
  const timer = setTimeout(done, 3000);
  ws.onopen = () => ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression, returnByValue: true } }));
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id === 1) done(m.result?.result?.value); };
  ws.onerror = () => done();
});
// [name, launch, expected page URLs, the page that must be visible, restarts or 'exit', windowless before that]
const cases = mac ? [
  ['open', open([]), [AGENTS], AGENTS],
  ['open in the background', open(['-g']), [AGENTS], AGENTS],
  ['terminal', terminal, [AGENTS], AGENTS],
  ['open with a link', open([], [], [link]), [AGENTS, link], link],
  ['open --no-startup-window', open([], ['--no-startup-window']), []],
  ['open --headless', open([], ['--headless']), []],
  ['started by a program', direct(), []],
  ['restart after open', open([]), [AGENTS, HELP, link], link, 2],
  ['restart after a start by a program', direct(), [AGENTS, HELP, link], link, 2, 'windowless'],
] : [
  ['terminal', terminal, [AGENTS], AGENTS],
  ['desktop entry', direct('--shuttle-open-agents'), [AGENTS], AGENTS],
  ['started by a program', direct(), []],
  ['program with a link', direct(link), [AGENTS, link], link],
  ['restart after a terminal start', terminal, [AGENTS, HELP, link], link, 2],
  ['restart after the desktop entry', direct('--shuttle-open-agents'), [AGENTS, HELP, link], link, 2],
  ['restart after a start by a program', direct(), [AGENTS, HELP, link], link, 2, 'windowless'],
  ['restart after a program with a link', direct(link), [AGENTS, HELP, link], link, 2],
  ['exit after the desktop entry', direct('--shuttle-open-agents'), [], undefined, 'exit'],
  ['exit after a start by a program', direct(), [], undefined, 'exit', 'windowless'],
];

const pids = (prof) => spawnSync('ps', ['-axo', 'pid=,args=']).stdout.toString().split('\n')
  .filter((l) => l.includes(`user-data-dir=${prof}`) && !l.includes('; sleep 60')).map((l) => parseInt(l, 10));

async function portOf(prof) {
  for (let i = 0; i < 80; i++) {
    await sleep(250);
    try {
      const port = parseInt(fs.readFileSync(path.join(prof, 'DevToolsActivePort'), 'utf8'), 10);
      if (port && (await fetch(`http://127.0.0.1:${port}/json/version`)).ok) return port;
    } catch { /* not yet */ }
  }
  throw Error('did not start');
}

// The pages once they match, else whatever is there after 10 s. "No window" is watched for 4 s.
async function settle(port, want, visible) {
  const urls = async () => (await pages(port)).map((t) => t.url).sort();
  const same = (got) => JSON.stringify(got) === JSON.stringify([...want].sort());
  if (!want.length) {
    let got = [];
    for (let i = 0; i < 16 && !got.length; i++) { await sleep(250); got = await urls(); }
    return { ok: !got.length, got };
  }
  let got;
  for (let i = 0; i < 20; i++) {
    await sleep(500);
    got = await urls();
    const page = (await pages(port)).find((t) => t.url === visible);
    const state = page && await evaluate(page, 'document.visibilityState');
    if (same(got) && state === 'visible') return { ok: true, got };
  }
  const states = [];
  for (const t of await pages(port)) states.push(`${t.url} is ${await evaluate(t, 'document.visibilityState')}`);
  return { ok: false, got: states };
}

async function restart(prof, port) {
  const base = `http://127.0.0.1:${port}`;
  const have = await pages(port);
  const tab = async (url) => have.find((t) => t.url === url) ?? (await fetch(`${base}/json/new?${url}`, { method: 'PUT' })).json();
  const work = await tab(link);
  const help = await tab(HELP);
  await sleep(1500);
  await fetch(`${base}/json/activate/${work.id}`);
  await sleep(1500); // The session file is written with a delay.
  const selected = (await pages(port)).find((t) => t.url === link);
  if (!selected || await evaluate(selected, 'document.visibilityState') !== 'visible') throw Error('the work tab is not selected before the restart');
  const old = pids(prof);
  fs.rmSync(path.join(prof, 'DevToolsActivePort'), { force: true });
  evaluate(help, "chrome.send('restart')");
  for (let i = 0; i < 40 && pids(prof).some((p) => old.includes(p)); i++) await sleep(250);
  return portOf(prof);
}

// Exit with a window open: every process of the profile must end.
async function exit(prof, port) {
  const page = await (await fetch(`http://127.0.0.1:${port}/json/new?${HELP}`, { method: 'PUT' })).json();
  await sleep(1500);
  evaluate(page, "location.href = 'chrome://quit'");
  for (let i = 0; i < 40 && pids(prof).length; i++) await sleep(250);
  return { ok: !pids(prof).length, got: pids(prof).length ? 'still running' : 'ended' };
}

async function run([name, launch, want, visible, restarts = 0, windowless]) {
  const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-window-'));
  let result;
  try {
    launch([`--user-data-dir=${prof}`, '--no-first-run', '--no-default-browser-check',
      ...(mac ? ['--use-mock-keychain'] : ['--password-store=basic', '--ozone-platform=x11']),
      '--remote-debugging-port=0', '--shuttle-disable-update-check',
      // Else a page counts as hidden while a window of the person at this Mac covers it.
      '--disable-backgrounding-occluded-windows']);
    let port = await portOf(prof);
    if (windowless && !(await settle(port, [])).ok) throw Error('a window opened before the restart');
    if (restarts === 'exit') result = await exit(prof, port);
    for (let i = 0; i < restarts; i++) {
      port = await restart(prof, port);
      result = await settle(port, want, visible);
      if (!result.ok) break;
    }
    if (!restarts) result = await settle(port, want, visible);
  } catch (e) { result = { ok: false, got: String(e) }; } finally {
    for (let i = 0; i < 20 && pids(prof).length; i++) {
      for (const pid of pids(prof)) { try { process.kill(pid, 'SIGKILL'); } catch { /* gone */ } }
      await sleep(100);
    }
    if (!mac) spawnSync('pkill', ['-KILL', '-f', `user-data-dir=${prof}`]); // The terminal case's shell.
    fs.rmSync(prof, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
  const { ok, got } = result;
  console.log(`${ok ? 'PASS' : 'FAIL'} ${name}: ${JSON.stringify(got)}${ok ? '' : `, expected ${JSON.stringify(want)}`}`);
  return ok;
}

const only = process.argv[3]; // Optional: only the cases whose name contains this.
if (only) cases.splice(0, cases.length, ...cases.filter(([name]) => name.includes(only)));
if (!cases.length) { console.error(`no case matches "${only}"`); process.exit(2); }
const results = [];
for (let i = 0; i < cases.length; i += 4) results.push(...await Promise.all(cases.slice(i, i + 4).map(run)));
site.closeAllConnections();
site.close();
const failed = results.filter((ok) => !ok).length;
console.log(failed ? `${failed} FAILED` : 'ALL OK');
process.exit(failed ? 1 : 0);
