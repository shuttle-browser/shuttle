// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// An agent's tab must not come back as the user's after a restart:
// - pinned: pinning hands the tab to the user and closes the agent's tab, but the page can keep that one open ("Leave
//   page?", cancelled). The browser saves pinned tabs as plain URLs, so a saved agent pin would open with the user's
//   cookies. The user's own pins must still come back.
// - "Use current pages" (settings, On startup) saves plain URLs too: the user's open pages only.
// And the browser must not unload (discard) an agent's tab to free memory: the agent would lose the tab and its page.
// Usage: node scripts/test-agent-pin.mjs <Shuttle.app | binary>   (headless, see lib/launch.mjs)
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import {check, run, sleep, start, until, url} from './lib/launch.mjs';

// A preference the browser saved at exit.
function savedPref(profile, read) {
  for (const file of ['Preferences', 'Secure Preferences']) {
    const value = read(JSON.parse(readFileSync(join(profile, 'Default', file), 'utf8')));
    if (value) return value;
  }
  return [];
}
const savedPins = profile => savedPref(profile, prefs => prefs.pinned_tabs).map(pin => new URL(pin.url).pathname);
async function setUp(profile) {
  const b = await start(profile, url('/user'));
  await b.loaded('/user');
  const {page} = await b.agentTab('pin', '/agent');
  const pin = async path => {
    const {id} = await b.loaded(path);
    await b.ext(`chrome.tabs.update(${id}, {pinned: true}).then(tab => tab.pinned)`);
  };
  const activate = id => b.ext(`chrome.tabs.update(${id}, {active: true}).then(() => 1)`);
  // Asks to unload a background tab: 'discarded', 'refused' or another error.
  const discard = id => b.ext(`chrome.tabs.discard(${id}).then(tab => tab?.discarded ? 'discarded' : 'no result',
      error => error.message.startsWith('Cannot discard tab with id') ? 'refused' : error.message)`);
  const home = () => until(async () => (await b.tabs()).find(
      t => t.url === 'chrome://agents/' && t.pinned && t.status === 'complete'), 'home tab');
  return {...b, page, pin, activate, discard, home};
}

async function testPin(profile) {
  const b = await setUp(profile), {page} = b;
  await b.send('Target.createTarget', {url: url('/user-pin')});
  // A page that asks before it is left stays the agent's when pinned; that needs a real click on it first.
  await b.send('Page.enable', {}, page);
  await b.evaluate(page, `addEventListener('beforeunload', event => event.preventDefault()); 1`);
  await b.activate((await b.loaded('/agent')).id);
  for (const type of ['mousePressed', 'mouseReleased']) {
    await b.send('Input.dispatchMouseEvent', {type, x: 50, y: 50, button: 'left', clickCount: 1}, page);
  }
  await b.pin('/agent');
  await until(() => b.events.find(e => e.method === 'Page.javascriptDialogOpening'), 'leave prompt');
  await b.send('Page.handleJavaScriptDialog', {accept: false}, page);
  await sleep(1000);
  await b.pin('/user-pin');
  const pinned = (await b.tabs()).filter(t => t.pinned && t.url.startsWith(url('/'))).map(t => new URL(t.url).pathname);
  if (pinned.join() !== '/agent,/user-pin') throw Error(`setup: pinned ${pinned}`);
  await b.quit();
  check("only the user's pins are saved", savedPins(profile), ['/user-pin']);
}

async function testDiscard(profile) {
  const b = await setUp(profile);
  await b.send('Target.createTarget', {url: url('/user2')});
  const user2 = (await b.loaded('/user2')).id;
  await b.activate((await b.loaded('/user')).id);
  check("the agent's tab can't be unloaded", await b.discard((await b.loaded('/agent')).id), 'refused');
  check("the home tab can't be unloaded", await b.discard((await b.home()).id), 'refused');
  if (await b.discard(user2) !== 'discarded') throw Error("control: the user's background tab wasn't unloaded either");
  await b.quit();
}

async function testCurrentPages(profile) {
  const b = await setUp(profile);
  const {targetId} = await b.send('Target.createTarget', {url: 'chrome://settings/onStartup'});
  const settings = await b.attach(targetId);
  await until(() => b.evaluate(settings, 'document.readyState === "complete" && !!document.querySelector("settings-ui")'), 'settings');
  await b.home();
  await b.evaluate(settings, `chrome.send('setStartupPagesToCurrentPages'); 1`);
  await sleep(1000);
  await b.quit();
  check('"Use current pages" saves only the user\'s pages', savedPref(profile, prefs => prefs.session?.startup_urls).map(u => u.replace(url(''), '')), ['/user']);
}

await run(testPin, testDiscard, testCurrentPages);
