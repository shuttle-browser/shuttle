// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_SESSION_MANAGER_H_
#define CHROME_BROWSER_SHUTTLE_SESSION_MANAGER_H_

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "build/build_config.h"
#include "chrome/browser/shuttle/tab_placement.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/tab_groups/tab_group_id.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"

class Profile;
class ScopedKeepAlive;
class ScopedProfileKeepAlive;

namespace content {
class WebContents;
}

namespace network::mojom {
class CookieManager;
}

namespace shuttle {

class HomeTabManager;
class ProfileRegistry;

// A session is one run of an agent (an agent profile). Its tabs are leased
// to it exclusively. All tabs of an agent, across its sessions, form one tab
// group with the agent's name and color.
struct Session {
  Session();
  Session(const Session&);
  ~Session();

  std::string id;
  // Agent (profile) id.
  std::string agent;
  base::Time opened;
  // Last agent or user activity: MCP calls naming the session or one of its
  // tabs, client messages on its CDP connections, a person switching to one
  // of its tabs. Wall clock for display, ticks for the idle check (they don't
  // advance while the machine sleeps).
  base::Time last_activity;
  base::TimeTicks last_activity_ticks;
  // When last_activity was last written to the agent's persistent record
  // (ProfileRegistry::RecordActivity, at most once a minute per session).
  base::TimeTicks activity_recorded_ticks;
  // Closed after this long without activity; zero = never.
  base::TimeDelta idle_timeout;
  // MCP tool calls in flight (BeginWork/EndWork).
  int pending_calls = 0;
  // Session-local sound choice. New sessions start quiet; popups inherit it.
  bool muted = true;
  // Tabs leased to it, including popups not yet in a tab strip.
  int leased_tabs = 0;
  // Opened by a tab restore, so no client closes it: ends with its last tab.
  bool close_with_last_tab = false;
};

// Browser-wide default idle timeout of MCP sessions:
// --shuttle-session-idle-timeout=<minutes> (0 = off; "<n>s" = seconds, for
// probes). Default 30 minutes.
base::TimeDelta DefaultSessionIdleTimeout();

// Also keeps the session tab groups in sync with the agents' identities, both
// ways: identity changes restyle the groups, and renaming or recoloring a
// group in the tab strip updates the agent.
class SessionManager : public TabStripModelObserver {
 public:
  SessionManager(Profile* profile, ProfileRegistry* registry);
  SessionManager(const SessionManager&) = delete;
  SessionManager& operator=(const SessionManager&) = delete;
  ~SessionManager() override;

  // `idle_timeout`: zero = never; nullopt = no timeout either (sessions the
  // browser opens for the user: chrome://agents "Open tab", a tab handed to
  // an agent). MCP's open-session passes DefaultSessionIdleTimeout().
  const Session& Open(const std::string& agent_id,
                      std::optional<base::TimeDelta> idle_timeout =
                          std::nullopt);
  // Records activity. No-op for unknown sessions.
  void Touch(const std::string& session_id);
  // Writes every open session's last activity to its agent's persistent
  // record, unthrottled (browser shutdown: activity since the last
  // once-a-minute write would be lost otherwise).
  void RecordAllActivity();
  // An MCP tool call for the session is running: the session doesn't idle
  // out until it ends (EndWork also counts as activity). No-op for unknown
  // sessions.
  void BeginWork(const std::string& session_id);
  void EndWork(const std::string& session_id);
  // Returns false if unknown.
  bool SetIdleTimeout(const std::string& session_id, base::TimeDelta timeout);
  // Applies to current tabs, including popups, and future leases.
  // Returns false for an unknown session. Native tab mute remains available.
  bool SetMuted(const std::string& session_id, bool muted);
  // Latest activity of any of the agent's sessions; null if it has none.
  base::TimeTicks LastActivityOf(const std::string& agent_id) const;
  // One of the agent's sessions runs a tool call, or a person looks at one of
  // its tabs.
  bool IsAgentBusy(const std::string& agent_id) const;
  // The agent's open sessions, oldest first.
  std::vector<const Session*> SessionsOf(const std::string& agent_id) const;
  // Closes tabs that a CDP connection created (`target_ids`) and that are
  // still leased to `session_id`.
  void CloseCreatedTabs(const std::string& session_id,
                        const std::vector<std::string>& target_ids);
  const Session* Get(const std::string& session_id) const;
  std::vector<const Session*> List() const;

  // Closes the session's tabs and forgets it. Returns false if unknown.
  bool Close(const std::string& session_id);
  // Runs after a session closed (explicitly, or with its agent).
  using SessionClosedCallback =
      base::RepeatingCallback<void(const std::string& session_id)>;
  void SetSessionClosedCallback(SessionClosedCallback callback) {
    session_closed_callback_ = std::move(callback);
  }
  void CloseProfileSessions(const std::string& agent_id);

  // Re-applies the agent's name and color to its tab group (and repaints it,
  // for the avatar).
  void RefreshGroups(const std::string& agent_id);

  // Opens a background tab in the session's profile partition, leased to
  // the session, and starts loading `url` (about:blank if empty).
  // `placement`: the window and index (OpenTabForUser); default: wherever
  // agent tabs open.
  base::expected<content::WebContents*, std::string> AllocateTab(
      const std::string& session_id,
      const GURL& url,
      std::optional<gfx::Size> viewport,
      const TabPlacement& placement = TabPlacement());
  void ReleaseTab(content::WebContents* contents);
  // Session restore must retain identity before creating/loading a page. The
  // The identity must still exist even when its original group is gone.
  std::map<std::string, std::string> CaptureRestoreData(
      content::WebContents* contents) const;
  bool RestoreTabLease(content::WebContents* contents,
                       const std::map<std::string, std::string>& data);
  void FinishRestoredTab(content::WebContents* contents);
  void RecordRestoreData(content::WebContents* contents,
                         bool include_navigation = false);
  // Closes without beforeunload/unload handlers (no dialog can keep the tab):
  // for automatic closes, which must not leave a tab behind.
  void DiscardTab(content::WebContents* contents);

  // For the user (chrome://agents): opens `url` (about:blank if empty) in a
  // new foreground tab of `agent_id`, leased to its latest session (or a new
  // one), and brings its window to the front. `placement` picks the window,
  // the index and whether the tab comes to the front.
  base::expected<content::WebContents*, std::string> OpenTabForUser(
      const std::string& agent_id,
      const GURL& url,
      const TabPlacement& placement = TabPlacement());
  // Activates `contents` in its tab strip and brings its window to the
  // front. Returns false if it isn't in a tab strip.
  static bool ShowTab(content::WebContents* contents);
  // For agents (CDP Page.bringToFront / Target.activateTarget): activates
  // `contents` in its tab strip, but only if its window isn't the active one
  // (that would switch the tab the user is looking at) and the tab currently
  // shown isn't leased to another session (the user may be watching it).
  // Never activates the window or the app, so agents can't steal focus.
  static void SelectTab(content::WebContents* contents);

  // For the user (tab context menu): hands a tab to `agent_id` (joins the
  // agent's tabs, see AdoptTab), starting the agent's tab group in the tab's
  // window if it has none there.
  void HandTabToAgent(content::WebContents* contents,
                      const std::string& agent_id);
  // For the user: takes a tab back from its agent. The page reopens in the
  // user's own storage as an ordinary tab next to it; the agent's tab closes.
  void TakeBackTab(content::WebContents* contents);
  // Returns the agent whose tab group is `group`, or "".
  std::string AgentOfGroup(const tab_groups::TabGroupId& group) const;
  // Agent of the session `contents` is leased to, or "".
  std::string AgentOf(content::WebContents* contents) const;

  // Leased tabs of a session, in tab strip order.
  std::vector<content::WebContents*> TabsOf(
      const std::string& session_id) const;

  // Sets a leased tab's viewport (device emulation, so it also holds while
  // the tab is active; background tabs are resized too). Returns the size
  // actually applied (clamped).
  gfx::Size SetViewport(content::WebContents* contents, const gfx::Size& size);

  // The cookie manager of the session's agent storage, or nullptr.
  network::mojom::CookieManager* CookieManagerOf(const std::string& session_id);

  base::WeakPtr<SessionManager> GetWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }

  // The viewport an agent set for a leased tab, if any.
  static std::optional<gfx::Size> ViewportOf(content::WebContents* contents);

  // Runs `done` once the tab can be captured with the agent's viewport: the
  // window's layout resets the view of the tab in front, which is what
  // captures copy. The tab may be gone by then.
  static void PrepareCapture(content::WebContents* contents,
                             base::OnceClosure done);

  // Marks a tab as being captured by a page tool until the result is
  // destroyed: such a capture may size the view itself.
  static base::ScopedClosureRunner MarkCapturing(
      content::WebContents* contents);
  static bool IsCapturing(content::WebContents* contents);

  // Returns the session a tab is leased to, or "".
  static std::string SessionOf(content::WebContents* contents);

  // Returns the tab for a CDP page target id, or nullptr.
  static content::WebContents* FindTab(const std::string& target_id);
  static std::string TargetIdOf(content::WebContents* contents);

  // Called by a lease when its tab opened `new_contents` (popup, noopener or
  // Cmd-click tab): it is leased to the same session.
  void OnTabOpened(const std::string& session_id,
                   content::WebContents* new_contents);

  // Called by a lease when it starts (1) and ends (-1).
  void CountLease(const std::string& session_id, int change);

  // TabStripModelObserver:
  void OnTabGroupChanged(const TabGroupChange& change) override;
  void TabGroupedStateChanged(TabStripModel* tab_strip,
                              std::optional<tab_groups::TabGroupId> old_group,
                              std::optional<tab_groups::TabGroupId> new_group,
                              tabs::TabHandle tab_handle) override;
  void OnTabStripModelDestroyed(TabStripModel* tab_strip) override;
  // A person switching to a session tab counts as activity.
  void OnTabStripModelChanged(
      TabStripModel* tab_strip,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;

 private:
  void Lease(content::WebContents* contents, const std::string& session_id);
  void CloseIfEmpty(const std::string& session_id);
  void AddToSessionGroup(base::WeakPtr<content::WebContents> contents,
                         const std::string& session_id);

  // A new tab in `agent_id`'s storage partition, not yet in a tab strip.
  std::unique_ptr<content::WebContents> CreateAgentContents(
      const std::string& agent_id,
      const GURL& url,
      bool hidden);
  // Makes a tab the user put into an agent's group the agent's (also one taken
  // from another agent): leased to the agent's latest session (or a new one),
  // reopened in the agent's storage if it isn't there (a page can't change
  // storage partitions).
  void AdoptTab(base::WeakPtr<content::WebContents> contents,
                const std::string& agent_id);
  // A leased tab the user dragged out of its agent's group goes back to the
  // user, like "Take back from agent". Waits while a tab drag runs (the tab
  // may still be dropped into a group); gives up after `attempts_left`.
  void TakeBackIfUngrouped(base::WeakPtr<content::WebContents> contents,
                           int attempts_left);
  const Session* LatestSession(const std::string& agent_id) const;
  void Observe(TabStripModel* tab_strip);
  // Returns the tab strip holding `group`, or nullptr.
  TabStripModel* FindGroup(const tab_groups::TabGroupId& group) const;

  raw_ptr<Profile> profile_;
  raw_ptr<ProfileRegistry> registry_;
  // Home tabs of the profile's windows; knows which windows agents opened.
  std::unique_ptr<HomeTabManager> home_tabs_;
  std::map<std::string, Session> sessions_;
  // Includes leased popups before they enter a tab strip.
  std::vector<base::WeakPtr<content::WebContents>> leased_tabs_;

  // Closes sessions idle past their timeout; runs while a session has one.
  void CheckIdle();
  void UpdateIdleTimer();
  base::RepeatingTimer idle_timer_;
#if BUILDFLAG(IS_LINUX)
  // Keeps the browser running while any session is open, so closing the last
  // window (Shuttle started from the menu or a terminal) doesn't stop the
  // server under a working agent. With no session it quits like an app.
  // macOS keeps running anyway (AppController), and an extra keep-alive there
  // would block Cmd-Q.
  // The profile keep-alive stops the profile (and this manager with its
  // sessions) from being destroyed when its last window closes.
  // Both are dropped once the user quits (menu Exit): see QuitWatcher.
  void UpdateKeepAlive();
  void ReleaseKeepAliveForQuit();
  class QuitWatcher;
  std::unique_ptr<QuitWatcher> quit_watcher_;
  std::unique_ptr<ScopedKeepAlive> sessions_keep_alive_;
  std::unique_ptr<ScopedProfileKeepAlive> sessions_profile_keep_alive_;
#endif
  SessionClosedCallback session_closed_callback_;
  // The agent's tab group in `tab_strip`, if it has one there.
  std::optional<tab_groups::TabGroupId> GroupOfAgentIn(
      const std::string& agent_id,
      const TabStripModel* tab_strip) const;
  // Starts the agent's group in `tab_strip` with the tab at `index` (not for
  // an unknown agent).
  void StartGroup(TabStripModel* tab_strip,
                  int index,
                  const std::string& agent_id);

  // Tab group -> agent id: one group per window the agent has tabs in.
  // Created with the agent's first tab there (a tab group can't be empty).
  // Groups that closed stay listed (ids are unique; FindGroup skips them).
  std::map<tab_groups::TabGroupId, std::string> group_agents_;
  std::set<raw_ptr<TabStripModel>> observed_;
  // Set while this class changes group visuals itself.
  bool applying_visuals_ = false;
  base::WeakPtrFactory<SessionManager> weak_factory_{this};
};

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_SESSION_MANAGER_H_
