// Whose tab is it? New tabs opened while an agent's tab is active: only tabs from the agent's own pages join its group.
// Tabs opened by extensions or by pages in the user's tabs stay ordinary tabs and load once, with the user's cookies.
// Usage: node scripts/test-tab-owner.mjs <Shuttle.app | binary>   (headless, see lib/launch.mjs)
import {check, run, seen, sleep, start, until, url} from './lib/launch.mjs';

await run(async function tabOwner(profile) {
  const b = await start(profile, 'about:blank');
  const tabAt = async path => (await b.tabs()).find(t => t.url === url(path));
  const {page: userPage} = await b.userTab('/user');
  const agents = {}, groups = {user: -1};
  for (const agent of ['a', 'b']) {
    const {page, sessionId} = await b.agentTab(agent, `/${agent}1`);
    agents[agent] = page;
    await b.mcp('allocate-tab', {sessionId, url: url(`/${agent}2`)});
    groups[agent] = (await b.loaded(`/${agent}2`)).group;
  }
  if (groups.a === -1 || groups.b === -1 || groups.a === groups.b) throw Error('agent groups not set up');

  const popup = async expression => {
    await b.ext('chrome.action.openPopup()');
    const target = await b.target('', '/popup.html');
    const session = await b.attach(target.targetId);
    await until(() => b.evaluate(session, 'document.readyState === "complete"'), 'popup page');
    // The popup may close before it answers.
    await Promise.race([b.evaluate(session, expression).catch(() => {}), sleep(1000)]);
  };
  const link = (path, rel = 'noopener') => `{const a = document.createElement('a'); a.href = '${url(path)}';
      a.target = '_blank'; a.rel = '${rel}'; document.body.append(a); a.click();} 1`;

  // Runs `open` with agent a's first tab active. The new tab must have loaded the case's page once, with the cookies of
  // `owner`, and be in the owner's group at position `at`.
  let n = 0;
  async function expect(name, owner, at, open) {
    const path = `/new${++n}`, problems = [], wanted = url(path);
    try {
      await b.ext(`chrome.tabs.update(${(await tabAt('/a1')).id}, {active: true})`);
      const old = await b.tabs(), before = new Set(old.map(t => t.id));
      const last = old.findLast(t => t.group === groups.a).index;
      await open(path, await tabAt('/a1'));
      const find = async () => (await b.tabs()).filter(t => !before.has(t.id));
      await until(async () => (await find()).length, 'new tab');
      await sleep(800);  // Adoption would come later.
      for (let i = 0; i < 20; i++) {
        const [tab] = await find();
        if (tab?.url === wanted && tab.status === 'complete') break;
        await sleep(100);
      }
      const now = await b.tabs(), added = now.filter(t => !before.has(t.id)), [tab] = added;
      if (added.length !== 1) problems.push(`${added.length} new tabs`);
      if (tab?.url !== wanted || tab.status !== 'complete') {
        problems.push(`shows ${tab?.url || 'nothing'} (${tab?.status})`);
      }
      if (tab?.group !== groups[owner]) {
        problems.push(`in group of ${Object.keys(groups).find(k => groups[k] === tab?.group)}`);
      }
      const index = at === 'after a' ? last + 1 : undefined;
      if (index !== undefined && tab?.index !== index) problems.push(`at index ${tab?.index}, expected ${index}`);
      if (seen(path).join() !== `${path} ${owner}`) problems.push(`requests [${seen(path)}]`);
      for (const agent of ['a', 'b']) {
        const indices = now.filter(t => t.group === groups[agent]).map(t => t.index);
        if (indices.at(-1) - indices[0] !== indices.length - 1) problems.push(`group ${agent} not contiguous`);
      }
      for (const {id} of added) await b.ext(`chrome.tabs.remove(${id})`);
    } catch (error) {
      problems.push(error.message);
    }
    check(name, problems, []);
  }
  const create = properties => b.ext(`chrome.tabs.create(${JSON.stringify(properties)}).then(tab => tab.id)`);

  await expect('extension popup, link', 'user', 'after a', path => popup(link(path)));
  await expect('tabs.create, index inside the group', 'user', 'after a',
      (path, tab) => create({url: url(path), index: tab.index + 1}));
  await expect("user's page in the background, link", 'user', 'after a', path => b.evaluate(userPage, link(path)));
  await expect("agent's page, link", 'a', '', path => b.evaluate(agents.a, link(path)));
  await b.quit();
});
