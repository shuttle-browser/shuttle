// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import assert from 'node:assert/strict';
import {setTimeout as sleep} from 'node:timers/promises';
import {until, withBrowser} from './lib/isolated-browser.mjs';

await withBrowser(async ({send, attach, evaluate, mcp, ext, url, requests}) => {
  const failures = [];
  let count = 0;
  const tabs = () => ext('chrome.tabs.query({})');
  const tabFor = async target => {
    const info = (await send('Target.getTargetInfo', {targetId: target})).targetInfo;
    return until(async () => (await tabs()).find(t => t.url === info.url), 'tab metadata');
  };
  const seeds = {};
  for (const agent of ['destination-a', 'destination-b']) {
    await mcp('create-agent', {id: agent});
    const session = await mcp('open-session', {agent, idleTimeoutMinutes: 0});
    const first = await mcp('allocate-tab', {sessionId: session.sessionId, url: url('/' + agent)});
    await mcp('allocate-tab', {sessionId: session.sessionId, url: url('/' + agent + '-second')});
    const sid = await attach(first.targetId);
    await until(() => evaluate(sid, 'window.atStart'), 'agent seed document');
    await evaluate(sid, `document.cookie='identity=${agent};Path=/';true`);
    seeds[agent] = {session: session.sessionId, first: first.targetId};
  }
  // The explicit opener belongs to the older of two sessions of one identity.
  const newer = await mcp('open-session', {agent: 'destination-a', idleTimeoutMinutes: 0});
  await mcp('allocate-tab', {sessionId: newer.sessionId, url: url('/newer-session')});
  const a = await tabFor(seeds['destination-a'].first);
  const ordinary = await ext(`chrome.tabs.create(${JSON.stringify({url: url('/ordinary-seed'), windowId: a.windowId, index: 0, active: false})})`);
  const ordinaryTarget = await until(async () => (await send('Target.getTargets')).targetInfos.find(t => t.url === url('/ordinary-seed')), 'ordinary seed target');
  const ordinarySid = await attach(ordinaryTarget.targetId);
  await until(() => evaluate(ordinarySid, 'window.atStart'), 'ordinary seed document');
  await evaluate(ordinarySid, "document.cookie='identity=ordinary;Path=/';true");

  async function probe(label, properties, expectedAgent, expectedSession, redirect = false, keep = false) {
    const id = ++count;
    const path = (redirect ? '/redirect/' : '/destination/') + id;
    const finalPath = redirect ? '/final/' + id : path;
    let created;
    try {
      if (properties.sourceTarget) {
        const sourceSid = await attach(properties.sourceTarget);
        await evaluate(sourceSid, `window.open(${JSON.stringify(url(path))}, '_blank', ${JSON.stringify(properties.features || '')}); true`);
        created = await until(async () => (await tabs()).find(t => [url(path), url(finalPath)].includes(t.url)), label + ' tab');
      } else {
        created = await ext(`chrome.tabs.create(${JSON.stringify({...properties, url: url(path)})})`);
      }
      const target = await until(async () => (await send('Target.getTargets')).targetInfos.find(t => t.url === url(finalPath)), label + ' target');
      const sid = await attach(target.targetId);
      await until(() => evaluate(sid, 'window.atStart'), label + ' document');
      await until(async () => (await tabs()).find(t => t.id === created.id && t.status === 'complete'), label + ' completion');
      // Inspect after completion and queued insertion/adoption callbacks.
      await sleep(500);
      const cookie = 'identity=' + (expectedAgent || 'ordinary');
      for (const hop of redirect ? [path, finalPath] : [path]) {
        const seen = requests.filter(r => r.path === hop);
        assert.equal(seen.length, 1, label + ': exactly one request for ' + hop);
        assert.equal(seen[0].headers.cookie, cookie, label + ': first-request cookies');
      }
      assert.equal(await evaluate(sid, 'document.cookie'), cookie, label + ': document storage');
      const sessions = (await mcp('list-sessions')).sessions;
      const owners = sessions.filter(s => s.tabs.some(t => t.targetId === target.targetId));
      if (expectedAgent) {
        assert.equal(owners.length, 1, label + ': lease exists');
        assert.equal(owners[0].agent, expectedAgent, label + ': agent identity');
        assert.equal(owners[0].sessionId, expectedSession, label + ': exact opener session');
      } else {
        assert.equal(owners.length, 0, label + ': ordinary tab has no agent lease');
        assert.equal((await tabs()).find(t => t.id === created.id).groupId, -1, label + ': ordinary group');
      }
      if (properties.pinned) assert.equal((await tabs()).find(t => t.id === created.id).pinned, true, label + ': pin retained');
      console.log('PASS ' + label);
      return created;
    } catch (error) {
      failures.push(label + ': ' + error.message);
      console.error('FAIL ' + failures.at(-1));
    } finally {
      if (created && !keep) await ext(`chrome.tabs.remove(${created.id}).catch(() => {})`);
    }
  }

  for (const active of [false, true]) {
    for (const edge of ['start', 'inside', 'end']) {
      const parent = await tabFor(seeds['destination-a'].first);
      const group = (await tabs()).filter(t => t.windowId === parent.windowId && t.groupId === parent.groupId).sort((a,b) => a.index-b.index);
      const index = edge === 'start' ? group[0].index : edge === 'inside' ? group[0].index + 1 : group.at(-1).index + 1;
      await ext(`chrome.tabs.update(${parent.id},{active:true})`);
      await probe(`ordinary ${edge} active=${active}`, {windowId: parent.windowId, index, active}, null, null);
      await probe(`agent opener ${edge} active=${active}`, {windowId: parent.windowId, index, active, openerTabId: parent.id}, 'destination-a', seeds['destination-a'].session);
    }
  }
  const parent = await tabFor(seeds['destination-a'].first);
  const b = await tabFor(seeds['destination-b'].first);
  if (b.windowId !== parent.windowId) await ext(`chrome.tabGroups.move(${b.groupId},${JSON.stringify({windowId: parent.windowId, index: -1})})`);
  const other = await tabFor(seeds['destination-b'].first);
  await probe('agent opener wins over another group', {windowId: parent.windowId, index: other.index, active: false, openerTabId: parent.id}, 'destination-a', seeds['destination-a'].session);
  await probe('ordinary opener wins over agent adjacency', {windowId: parent.windowId, index: parent.index + 1, active: true, openerTabId: ordinary.id}, null, null);
  await probe('pinned ordinary beside agent', {windowId: parent.windowId, index: parent.index + 1, pinned: true, active: false}, null, null);
  await probe('pinned agent opener keeps its lease', {windowId: parent.windowId, index: parent.index + 1, pinned: true, active: false, openerTabId: parent.id}, 'destination-a', seeds['destination-a'].session);
  await probe('agent redirect', {windowId: parent.windowId, active: false, openerTabId: parent.id}, 'destination-a', seeds['destination-a'].session, true);
  await probe('ordinary redirect', {windowId: parent.windowId, index: parent.index + 1, active: false}, null, null, true);
  await ext(`chrome.tabs.update(${parent.id},{active:true})`);
  await probe('default ordinary position', {windowId: parent.windowId, active: false}, null, null);
  await probe('clamped ordinary position', {windowId: parent.windowId, index: 100000, active: false}, null, null);
  const splitTab = await probe('split partner supplies agent ownership', {windowId: parent.windowId, splitWithTabId: parent.id, active: false}, 'destination-a', seeds['destination-a'].session, false, true);
  assert.ok(splitTab, 'split setup succeeded');
  const splitParent = await ext(`chrome.tabs.get(${parent.id})`);
  const splitChild = await ext(`chrome.tabs.get(${splitTab.id})`);
  assert.ok(splitParent.splitViewId >= 0, 'split was created');
  assert.equal(splitChild.splitViewId, splitParent.splitViewId, 'both halves share the split');
  const splitMembers = (await tabs()).filter(t => t.splitViewId === splitParent.splitViewId).sort((a,b) => a.index-b.index);
  await ext(`chrome.tabs.update(${parent.id},{active:true})`);
  await probe('ordinary insertion inside a live split', {windowId: parent.windowId, index: splitMembers[0].index + 1, active: false}, null, null);
  assert.equal((await ext(`chrome.tabs.get(${parent.id})`)).splitViewId, splitParent.splitViewId, 'ordinary insertion preserves the existing split');
  await ext(`chrome.tabs.remove(${splitTab.id})`);
  const pinnedParent = await probe('pinned split parent', {windowId: parent.windowId, pinned: true, active: false, openerTabId: parent.id}, 'destination-a', seeds['destination-a'].session, false, true);
  assert.ok(pinnedParent);
  const pinnedChild = await probe('split with pinned agent partner', {windowId: parent.windowId, splitWithTabId: pinnedParent.id, active: false}, 'destination-a', seeds['destination-a'].session, false, true);
  assert.ok(pinnedChild);
  const pinPair = await ext(`chrome.tabs.query({windowId:${parent.windowId}})`);
  const pinOne = pinPair.find(t => t.id === pinnedParent.id);
  const pinTwo = pinPair.find(t => t.id === pinnedChild.id);
  assert.ok(pinOne.pinned && pinTwo.pinned && pinOne.splitViewId >= 0);
  assert.equal(pinOne.splitViewId, pinTwo.splitViewId, 'pinned split retains both ownership and pinning');
  await ext(`chrome.tabs.remove([${pinnedParent.id},${pinnedChild.id}])`);
  await probe('native frame opener', {sourceTarget: seeds['destination-a'].first}, 'destination-a', seeds['destination-a'].session);
  await probe('native noopener source partition', {sourceTarget: seeds['destination-a'].first, features: 'noopener'}, 'destination-a', seeds['destination-a'].session, true);
  await ext(`chrome.tabs.update(${parent.id},{active:true})`);
  assert.equal((await ext(`chrome.tabs.get(${ordinary.id})`)).active, false, 'ordinary native source stays background');
  await probe('native ordinary opener while agent active', {sourceTarget: ordinaryTarget.targetId}, null, null);
  await ext(`chrome.tabs.update(${parent.id},{pinned:true,active:true})`);
  await sleep(500);
  const pinnedSourceOwner = (await mcp('list-sessions')).sessions.find(s => s.tabs.some(t => t.targetId === seeds['destination-a'].first));
  assert.equal(pinnedSourceOwner?.sessionId, seeds['destination-a'].session, 'pinning preserves the original source target and exact session after callbacks');
  await probe('native pinned agent opener', {sourceTarget: seeds['destination-a'].first}, 'destination-a', seeds['destination-a'].session);
  await ext(`chrome.tabs.update(${parent.id},{pinned:false})`);
  const conflictPath = '/split-conflict';
  const conflict = await ext(`chrome.tabs.create(${JSON.stringify({url: url(conflictPath), windowId: parent.windowId, splitWithTabId: other.id, openerTabId: parent.id})}).then(() => false, () => true)`);
  assert.equal(conflict, true, 'conflicting split identity rejected');
  await sleep(500);
  assert.equal(requests.filter(r => r.path === conflictPath).length, 0, 'split rejection precedes request');
  assert.deepEqual(failures, [], `${failures.length} of ${count} destination cases failed`);
  console.log(`PASS: ${count} destination cases and conflicting split refusal`);
});
