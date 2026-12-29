// Agents' tabs after a restart and from "recently closed": they come back in the agent's storage or not at all, never as
// the user's. Usage: node scripts/test-agent-restore.mjs <Shuttle.app | binary>   (headless, see lib/launch.mjs)
import {check, requests, run, seen, sleep, start, until, url} from './lib/launch.mjs';

await run(async function agentRestore(profile) {
  let b = await start(profile, 'about:blank');
  await b.userTab('/user');
  await b.agentTab('keep', '/keep');
  const gone = await b.agentTab('gone', '/gone');
  await b.agentTab('temp', '/temp', {throwaway: true});

  // Close two agents' tabs, delete one of the agents, and reopen both from the history.
  const close = async path => {
    await b.ext(`chrome.tabs.remove(${(await b.loaded(path)).id})`);
    return until(() => b.ext(`chrome.sessions.getRecentlyClosed({maxResults: 25}).then(list => list.map(e => e.tab)
        .find(t => t?.url === '${url(path)}')?.sessionId)`), `${path} in the history`);
  };
  const restore = id => b.ext(`chrome.sessions.restore('${id}').then(() => 1, () => 0)`);
  const goneEntry = await close('/gone'), tempEntry = await close('/temp');
  await b.mcp('delete-agent', {id: gone.id});
  await restore(goneEntry);
  await restore(tempEntry);
  await sleep(1500);
  check("a deleted agent's tab doesn't come back", [seen('/gone').length, (await b.tabs()).some(t => t.url === url('/gone'))], [1, false]);
  check("a throwaway agent's tab doesn't come back", [seen('/temp').length, (await b.tabs()).some(t => t.url === url('/temp'))], [1, false]);
  await b.quit();

  requests.length = 0;
  b = await start(profile, '--restore-last-session');
  await b.loaded('/keep');
  await b.loaded('/user');
  const lease = await until(async () => (await b.mcp('list-sessions')).sessions.find(s => s.tabs.some(t => t.url === url('/keep'))), 'session of the restored tab');
  check("after a restart the agent's tab is the agent's again", lease.agent, 'keep');
  check("and loads with the agent's cookies", seen('/keep'), ['/keep keep']);
  check("the user's tab loads with the user's cookies", seen('/user'), ['/user user']);
  await b.quit();
});
