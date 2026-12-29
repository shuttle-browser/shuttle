// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/session_manager.h"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

#include "base/auto_reset.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected_macros.h"
#include "base/values.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/headless/headless_mode_util.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/shuttle/agent_restore_data.h"
#include "chrome/browser/shuttle/home_tab_manager.h"
#include "chrome/browser/shuttle/profile_registry.h"
#include "chrome/browser/shuttle/switches.h"
#include "chrome/browser/tab_list/tab_removed_reason.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_muted_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/content_settings/core/common/content_settings.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/keep_alive_registry/keep_alive_types.h"
#include "components/keep_alive_registry/scoped_keep_alive.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "services/network/public/mojom/cookie_manager.mojom.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/url_constants.h"

namespace shuttle {

namespace {

// Chrome's minimum window size doesn't apply to a hidden tab's viewport, but
// keep sizes sane.
constexpr int kMinViewport = 100;
constexpr int kMaxViewport = 8192;

// How long a capture waits for the page to get the agent's viewport.
constexpr base::TimeDelta kViewportTimeout = base::Seconds(2);

// Applies an agent's viewport size with device emulation (an internal
// DevTools session): unlike WebContents::Resize, it also holds for the active
// tab, whose view otherwise follows the window.
class ViewportEmulator : public content::DevToolsAgentHostClient {
 public:
  ViewportEmulator() = default;
  ViewportEmulator(const ViewportEmulator&) = delete;
  ViewportEmulator& operator=(const ViewportEmulator&) = delete;
  ~ViewportEmulator() override {
    if (host_) {
      host_->DetachClient(this);
    }
    RunCallbacks();
  }

  // `done` runs (always asynchronously) once the page has the size, or when
  // that can't be known: no host, or no answer in time (the page is busy or
  // shows a dialog).
  void Apply(content::WebContents* contents,
             const gfx::Size& size,
             base::OnceClosure done = base::OnceClosure()) {
    if (done) {
      callbacks_.push_back(std::move(done));
    }
    if (!host_) {
      host_ = content::DevToolsAgentHost::GetOrCreateFor(contents);
      if (!host_ || !host_->AttachClient(this)) {
        host_ = nullptr;
        RunCallbacks();
        return;
      }
    }
    base::DictValue message;
    message.Set("id", ++last_id_);
    message.Set("method", "Emulation.setDeviceMetricsOverride");
    message.Set("params", base::DictValue()
                              .Set("width", size.width())
                              .Set("height", size.height())
                              .Set("deviceScaleFactor", 0)
                              .Set("mobile", false));
    std::string json = base::WriteJson(message).value_or("{}");
    if (!callbacks_.empty() && !timeout_.IsRunning()) {
      timeout_.Start(FROM_HERE, kViewportTimeout,
                     base::BindOnce(&ViewportEmulator::RunCallbacks,
                                    base::Unretained(this)));
    }
    host_->DispatchProtocolMessage(this, base::as_byte_span(json));
  }

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost* host,
                               base::span<const uint8_t> message) override {
    if (callbacks_.empty()) {
      return;
    }
    std::optional<base::DictValue> reply = base::JSONReader::ReadDict(
        base::as_string_view(message), base::JSON_PARSE_RFC);
    if (reply && reply->FindInt("id") == last_id_) {
      RunCallbacks();
    }
  }
  void AgentHostClosed(content::DevToolsAgentHost* host) override {
    host_ = nullptr;
    RunCallbacks();
  }
  std::string GetTypeForMetrics() override { return "Other"; }

 private:
  // Posted: the callers are inside the host's dispatch or a destructor.
  void RunCallbacks() {
    timeout_.Stop();
    for (base::OnceClosure& callback : std::exchange(callbacks_, {})) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, std::move(callback));
    }
  }

  scoped_refptr<content::DevToolsAgentHost> host_;
  int last_id_ = 0;
  std::vector<base::OnceClosure> callbacks_;
  base::OneShotTimer timeout_;
};

// Lease of a tab to a session: keeps the tab rendering like a foreground tab
// (a capture handle) and re-applies its viewport size after activation.
class AgentTabLease : public content::WebContentsUserData<AgentTabLease>,
                      public content::WebContentsObserver {
 public:
  ~AgentTabLease() override {
    if (manager_) {
      manager_->CountLease(session_id_, -1);
    }
  }

  const std::string& session_id() const { return session_id_; }
  const std::optional<gfx::Size>& viewport() const { return viewport_; }
  void set_viewport(const gfx::Size& size) {
    viewport_ = size;
    emulator_.Apply(web_contents(), size);
  }
  void RestoreViewport(base::OnceClosure done) {
    emulator_.Apply(web_contents(), *viewport_, std::move(done));
  }
  void count_capture(int delta) { captures_ += delta; }
  bool capturing() const { return captures_ > 0; }

  // content::WebContentsObserver:
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (manager_ && navigation->IsInPrimaryMainFrame() &&
        navigation->HasCommitted()) {
      manager_->RecordRestoreData(web_contents(), true);
    }
  }

  void DidOpenRequestedURL(content::WebContents* new_contents,
                           content::RenderFrameHost* source_render_frame_host,
                           const GURL& url,
                           const content::Referrer& referrer,
                           WindowOpenDisposition disposition,
                           ui::PageTransition transition,
                           bool started_from_context_menu,
                           bool renderer_initiated) override {
    if (manager_ && new_contents != web_contents()) {
      manager_->OnTabOpened(session_id_, new_contents);
    }
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    // Activating a tab snaps it to the window size; restore the agent's size
    // once it is in the background again.
    if (visibility != content::Visibility::HIDDEN || !viewport_) {
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<content::WebContents> contents,
                          gfx::Size size) {
                         if (contents) {
                           contents->Resize(gfx::Rect(size));
                         }
                       },
                       web_contents()->GetWeakPtr(), *viewport_));
  }

 private:
  friend class content::WebContentsUserData<AgentTabLease>;

  AgentTabLease(content::WebContents* contents,
                std::string session_id,
                base::WeakPtr<SessionManager> manager)
      : content::WebContentsUserData<AgentTabLease>(*contents),
        content::WebContentsObserver(contents),
        session_id_(std::move(session_id)),
        manager_(std::move(manager)),
        capture_(contents->IncrementCapturerCount(gfx::Size(),
                                                  /*stay_hidden=*/false,
                                                  /*stay_awake=*/true,
                                                  /*is_activity=*/false)) {
    if (manager_) {
      manager_->CountLease(session_id_, 1);
    }
  }

  std::string session_id_;
  base::WeakPtr<SessionManager> manager_;
  base::ScopedClosureRunner capture_;
  std::optional<gfx::Size> viewport_;
  ViewportEmulator emulator_;
  // Page tool screenshots in flight.
  int captures_ = 0;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(AgentTabLease);

struct TabLocation {
  raw_ptr<TabStripModel> tab_strip = nullptr;
  int index = TabStripModel::kNoTab;
  raw_ptr<BrowserWindowInterface> browser = nullptr;
};

// A tab dragged out of an agent's group: how long to wait for the drag to
// end before deciding (120 x 250 ms = 30 s).
constexpr int kTakeBackAttempts = 120;
constexpr base::TimeDelta kTakeBackRetryDelay = base::Milliseconds(250);

TabLocation FindInTabStrips(content::WebContents* contents) {
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    TabStripModel* tab_strip = browser->GetTabStripModel();
    if (!tab_strip) {
      continue;
    }
    int index = tab_strip->GetIndexOfWebContents(contents);
    if (index != TabStripModel::kNoTab) {
      return {tab_strip, index, browser};
    }
  }
  return {};
}

// How often idle sessions are looked for (also bounds the timeout's
// precision).
constexpr base::TimeDelta kIdleCheckInterval = base::Seconds(5);
constexpr base::TimeDelta kDefaultIdleTimeout = base::Minutes(30);

// True if `contents` is the active tab of the focused window: a person is
// looking at it.
bool IsInFrontOfUser(content::WebContents* contents) {
  // Headless windows can be "active" (activation is emulated) with no one
  // looking.
  if (headless::IsHeadlessMode()) {
    return false;
  }
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    TabStripModel* tab_strip = browser->GetTabStripModel();
    if (!tab_strip || tab_strip->GetActiveWebContents() != contents) {
      continue;
    }
    ui::BaseWindow* window = browser->GetWindow();
    return window && window->IsActive();
  }
  return false;
}

// Applies a session's sound choice with native tab mute metadata. The audio
// indicator reason keeps a session mute across navigations. An unmuted session
// leaves a page muted whose site may not play sound (content setting or
// policy); SoundContentSettingObserver lifts that mute with the block.
void ApplySessionSound(content::WebContents* contents, bool session_muted) {
  const GURL& url = contents->GetLastCommittedURL();
  const bool site_blocked =
      !session_muted &&
      HostContentSettingsMapFactory::GetForProfile(
          contents->GetBrowserContext())
              ->GetContentSetting(url, url, ContentSettingsType::SOUND) ==
          CONTENT_SETTING_BLOCK;
  SetTabAudioMuted(contents, session_muted || site_blocked,
                   site_blocked ? TabMutedReason::kContentSetting
                                : TabMutedReason::kAudioIndicator,
                   std::string());
}

std::string NewSessionId() {
  uint64_t value = base::RandUint64();
  return base::HexEncodeLower(base::byte_span_from_ref(value)).substr(0, 10);
}

}  // namespace

#if BUILDFLAG(IS_LINUX)
// Drops the session keep-alives when the user quits (menu Exit, chrome://quit):
// AttemptExit() marks the browser as quitting, then closes every window, and
// the keep-alives would otherwise keep the process running windowless.
class SessionManager::QuitWatcher : public BrowserCollectionObserver {
 public:
  explicit QuitWatcher(SessionManager* manager) : manager_(manager) {
    observation_.Observe(GlobalBrowserCollection::GetInstance());
  }
  void OnBrowserClosed(BrowserWindowInterface* browser) override {
    if (browser_shutdown::IsTryingToQuit()) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&SessionManager::ReleaseKeepAliveForQuit,
                                    manager_->weak_factory_.GetWeakPtr()));
    }
  }

 private:
  raw_ptr<SessionManager> manager_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver>
      observation_{this};
};
#endif  // BUILDFLAG(IS_LINUX)

base::TimeDelta DefaultSessionIdleTimeout() {
  static const base::TimeDelta timeout = [] {
    const base::CommandLine* command_line =
        base::CommandLine::ForCurrentProcess();
    if (!command_line->HasSwitch(kSessionIdleTimeoutSwitch)) {
      return kDefaultIdleTimeout;
    }
    std::string value =
        command_line->GetSwitchValueASCII(kSessionIdleTimeoutSwitch);
    const bool seconds = !value.empty() && value.back() == 's';
    if (seconds) {
      value.pop_back();
    }
    int amount = 0;
    if (!base::StringToInt(value, &amount) || amount < 0) {
      LOG(WARNING) << "Ignoring --" << kSessionIdleTimeoutSwitch << "="
                   << command_line->GetSwitchValueASCII(
                          kSessionIdleTimeoutSwitch);
      return kDefaultIdleTimeout;
    }
    return seconds ? base::Seconds(amount) : base::Minutes(amount);
  }();
  return timeout;
}

Session::Session() = default;
Session::Session(const Session&) = default;
Session::~Session() = default;

SessionManager::SessionManager(Profile* profile, ProfileRegistry* registry)
    : profile_(profile),
      registry_(registry),
      home_tabs_(std::make_unique<HomeTabManager>(profile)) {}

SessionManager::~SessionManager() = default;

const Session& SessionManager::Open(
    const std::string& agent_id,
    std::optional<base::TimeDelta> idle_timeout) {
  std::string id = NewSessionId();
  while (sessions_.contains(id)) {
    id = NewSessionId();
  }
  Session& session = sessions_[id];
  session.id = id;
  session.agent = agent_id;
  session.opened = base::Time::Now();
  session.last_activity = session.opened;
  session.last_activity_ticks = base::TimeTicks::Now();
  session.idle_timeout = idle_timeout.value_or(base::TimeDelta());
  session.activity_recorded_ticks = session.last_activity_ticks;
  registry_->RecordActivity(agent_id, session.opened);
  UpdateIdleTimer();
#if BUILDFLAG(IS_LINUX)
  UpdateKeepAlive();
#endif
  return session;
}

void SessionManager::Touch(const std::string& session_id) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return;
  }
  Session& session = it->second;
  session.last_activity = base::Time::Now();
  session.last_activity_ticks = base::TimeTicks::Now();
  // Persist it now and then, so an agent used in a long-lived session isn't
  // idle by its record after a restart or crash (bulk cleanup by age).
  if (session.last_activity_ticks - session.activity_recorded_ticks >=
      base::Minutes(1)) {
    session.activity_recorded_ticks = session.last_activity_ticks;
    registry_->RecordActivity(session.agent, session.last_activity);
  }
}

void SessionManager::RecordAllActivity() {
  for (auto& [id, session] : sessions_) {
    registry_->RecordActivity(session.agent, session.last_activity,
                              /*throttle=*/false);
  }
}

void SessionManager::BeginWork(const std::string& session_id) {
  auto it = sessions_.find(session_id);
  if (it != sessions_.end()) {
    ++it->second.pending_calls;
  }
}

void SessionManager::EndWork(const std::string& session_id) {
  auto it = sessions_.find(session_id);
  if (it != sessions_.end() && it->second.pending_calls > 0) {
    --it->second.pending_calls;
    Touch(session_id);
  }
}

bool SessionManager::SetIdleTimeout(const std::string& session_id,
                                    base::TimeDelta timeout) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return false;
  }
  it->second.idle_timeout = timeout;
  Touch(session_id);
  UpdateIdleTimer();
  return true;
}

std::vector<const Session*> SessionManager::SessionsOf(
    const std::string& agent_id) const {
  std::vector<const Session*> list;
  for (const auto& [id, session] : sessions_) {
    if (session.agent == agent_id) {
      list.push_back(&session);
    }
  }
  std::ranges::sort(list, {}, [](const Session* session) {
    return session->opened;
  });
  return list;
}

base::TimeTicks SessionManager::LastActivityOf(
    const std::string& agent_id) const {
  base::TimeTicks last;
  for (const auto& [id, session] : sessions_) {
    if (session.agent == agent_id) {
      last = std::max(last, session.last_activity_ticks);
    }
  }
  return last;
}

bool SessionManager::IsAgentBusy(const std::string& agent_id) const {
  for (const auto& [id, session] : sessions_) {
    if (session.agent == agent_id &&
        (session.pending_calls > 0 ||
         std::ranges::any_of(TabsOf(id), &IsInFrontOfUser))) {
      return true;
    }
  }
  return false;
}

void SessionManager::CloseCreatedTabs(
    const std::string& session_id,
    const std::vector<std::string>& target_ids) {
  if (browser_shutdown::IsTryingToQuit()) {
    return;
  }
  for (const std::string& target_id : target_ids) {
    content::WebContents* contents = FindTab(target_id);
    if (contents && SessionOf(contents) == session_id) {
      DiscardTab(contents);
    }
  }
}

void SessionManager::UpdateIdleTimer() {
  const bool needed = std::ranges::any_of(sessions_, [](const auto& entry) {
    return entry.second.idle_timeout.is_positive();
  });
  if (!needed) {
    idle_timer_.Stop();
  } else if (!idle_timer_.IsRunning()) {
    idle_timer_.Start(FROM_HERE, kIdleCheckInterval,
                      base::BindRepeating(&SessionManager::CheckIdle,
                                          base::Unretained(this)));
  }
}

void SessionManager::CheckIdle() {
  if (browser_shutdown::IsTryingToQuit()) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  std::vector<std::string> idle;
  for (auto& [id, session] : sessions_) {
    // A running tool call (e.g. a long wait-for) is activity until it ends;
    // each call has its own bounded timeout.
    if (!session.idle_timeout.is_positive() || session.pending_calls > 0 ||
        now - session.last_activity_ticks < session.idle_timeout) {
      continue;
    }
    // A person looking at one of its tabs keeps it open.
    if (std::ranges::any_of(TabsOf(id), &IsInFrontOfUser)) {
      Touch(id);
      continue;
    }
    idle.push_back(id);
  }
  for (const std::string& id : idle) {
    auto it = sessions_.find(id);
    if (it == sessions_.end()) {
      continue;
    }
    LOG(WARNING) << "Shuttle: closing session " << id << " after "
                 << it->second.idle_timeout.InSeconds()
                 << " s without activity";
    Close(id);
  }
}

#if BUILDFLAG(IS_LINUX)
void SessionManager::ReleaseKeepAliveForQuit() {
  quit_watcher_.reset();
  sessions_profile_keep_alive_.reset();
  sessions_keep_alive_.reset();
}

void SessionManager::UpdateKeepAlive() {
  if (browser_shutdown::IsTryingToQuit()) {
    return;
  }
  if (sessions_.empty()) {
    quit_watcher_.reset();
    sessions_profile_keep_alive_.reset();
    sessions_keep_alive_.reset();
  } else if (!sessions_keep_alive_) {
    sessions_keep_alive_ = std::make_unique<ScopedKeepAlive>(
        KeepAliveOrigin::REMOTE_DEBUGGING, KeepAliveRestartOption::DISABLED);
    sessions_profile_keep_alive_ = std::make_unique<ScopedProfileKeepAlive>(
        profile_, ProfileKeepAliveOrigin::kRemoteDebugging);
    quit_watcher_ = std::make_unique<QuitWatcher>(this);
  }
}
#endif

const Session* SessionManager::Get(const std::string& session_id) const {
  auto it = sessions_.find(session_id);
  return it == sessions_.end() ? nullptr : &it->second;
}

std::vector<const Session*> SessionManager::List() const {
  std::vector<const Session*> list;
  for (const auto& [id, session] : sessions_) {
    list.push_back(&session);
  }
  return list;
}

bool SessionManager::Close(const std::string& session_id) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return false;
  }
  std::string agent_id = it->second.agent;
  registry_->RecordActivity(agent_id, it->second.last_activity,
                            /*throttle=*/false);
  std::vector<content::WebContents*> tabs = TabsOf(session_id);
  // The user's active tab is one of the session's: the home tab gets focus
  // (the tabs close one by one; the next-tab rule would pick a sibling).
  for (content::WebContents* contents : tabs) {
    TabLocation location = FindInTabStrips(contents);
    if (location.tab_strip &&
        location.tab_strip->active_index() == location.index) {
      const int home = location.tab_strip->GetShuttleHomeTabIndex();
      if (home != TabStripModel::kNoTab) {
        location.tab_strip->ActivateTabAt(home);
      }
    }
  }
  // Discarded, not closed: a beforeunload dialog would keep a tab whose
  // session is gone.
  for (content::WebContents* contents : tabs) {
    DiscardTab(contents);
  }
  sessions_.erase(session_id);
  UpdateIdleTimer();
  // A throwaway agent's idle time runs from its last session's end.
  registry_->TouchThrowaway(agent_id);
  registry_->FlushCookies(agent_id);
  if (session_closed_callback_) {
    session_closed_callback_.Run(session_id);
  }
#if BUILDFLAG(IS_LINUX)
  // Last: releasing the keep-alive can start shutdown (no windows left).
  UpdateKeepAlive();
#endif
  return true;
}

void SessionManager::CloseProfileSessions(const std::string& agent_id) {
  std::vector<std::string> ids;
  for (const auto& [id, session] : sessions_) {
    if (session.agent == agent_id) {
      ids.push_back(id);
    }
  }
  for (const std::string& id : ids) {
    Close(id);
  }
}

base::expected<content::WebContents*, std::string> SessionManager::AllocateTab(
    const std::string& session_id,
    const GURL& requested_url,
    std::optional<gfx::Size> viewport,
    const TabPlacement& placement) {
  const Session* session = Get(session_id);
  if (!session) {
    return base::unexpected("Unknown session: " + session_id);
  }
  GURL url = requested_url.is_empty() ? GURL(url::kAboutBlankURL)
                                       : requested_url;
  if (!url.is_valid()) {
    return base::unexpected("Invalid URL: " + requested_url.spec());
  }

  std::unique_ptr<content::WebContents> new_contents =
      CreateAgentContents(session->agent, url, /*hidden=*/true);
  content::WebContents* contents = new_contents.get();
  // Lease before insertion, so the tab is never seen unleased.
  Lease(contents, session_id);

  NavigateParams params =
      placement.browser ? NavigateParams(placement.browser.get(), url,
                                         ui::PAGE_TRANSITION_AUTO_TOPLEVEL)
                        : NavigateParams(profile_.get(), url,
                                         ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.contents_to_insert = std::move(new_contents);
  params.disposition = WindowOpenDisposition::kNewBackgroundTab;
  params.tabstrip_index = placement.index;
  params.window_action =
      placement.browser ? NavigateParams::WindowAction::kNoAction
                        : NavigateParams::WindowAction::kShowWindowInactive;
  {
    // A window this opens is the agent's: it closes with the agent's tabs.
    base::AutoReset<bool> agent_tab = home_tabs_->OpeningAgentTab();
    Navigate(&params);
  }
  if (!FindInTabStrips(contents).tab_strip) {
    return base::unexpected("Could not open a tab");
  }
  AddToSessionGroup(contents->GetWeakPtr(), session_id);

  if (viewport) {
    SetViewport(contents, *viewport);
  }
  content::NavigationController::LoadURLParams load_params(url);
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  contents->GetController().LoadURLWithParams(load_params);
  return contents;
}

base::expected<content::WebContents*, std::string>
SessionManager::OpenTabForUser(const std::string& agent_id,
                               const GURL& url,
                               const TabPlacement& placement) {
  if (!registry_->Exists(agent_id)) {
    return base::unexpected("Unknown agent: " + agent_id);
  }
  const Session* session = LatestSession(agent_id);
  std::string session_id = session ? session->id : Open(agent_id).id;
  ASSIGN_OR_RETURN(content::WebContents * contents,
                   AllocateTab(session_id, url, std::nullopt, placement));
  if (placement.foreground && ShowTab(contents) && url.is_empty()) {
    // A blank tab the user opened ("+", chrome://agents) is for typing or
    // pasting a URL: focus the omnibox with "about:blank" selected, as a
    // user action (always select-all). Upstream only does this for the NTP,
    // so the omnibox kept a stray caret and a paste landed inside the text.
    for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
      TabStripModel* tab_strip = browser->GetTabStripModel();
      if (tab_strip && tab_strip->GetActiveWebContents() == contents) {
        if (BrowserWindow* window = BrowserWindow::FromBrowser(browser)) {
          window->SetFocusToLocationBar(/*is_user_initiated=*/true);
        }
        break;
      }
    }
  }
  return contents;
}

// static
bool SessionManager::ShowTab(content::WebContents* contents) {
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    TabStripModel* tab_strip = browser->GetTabStripModel();
    int index = tab_strip ? tab_strip->GetIndexOfWebContents(contents)
                          : TabStripModel::kNoTab;
    if (index == TabStripModel::kNoTab) {
      continue;
    }
    tab_strip->ActivateTabAt(index);
    if (ui::BaseWindow* window = browser->GetWindow()) {
      window->Show();
      window->Activate();
    }
    return true;
  }
  return false;
}

// static
void SessionManager::SelectTab(content::WebContents* contents) {
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    TabStripModel* tab_strip = browser->GetTabStripModel();
    int index = tab_strip ? tab_strip->GetIndexOfWebContents(contents)
                          : TabStripModel::kNoTab;
    if (index == TabStripModel::kNoTab) {
      continue;
    }
    ui::BaseWindow* window = browser->GetWindow();
    if (index == tab_strip->active_index() || (window && window->IsActive())) {
      return;
    }
    // Never pull the visible tab away from another session's tab: the user
    // may be watching it while typing in another app (the window is then not
    // active). Only a tab the user owns, or one of the same session, is
    // replaced.
    content::WebContents* visible = tab_strip->GetActiveWebContents();
    std::string visible_session = visible ? SessionOf(visible) : std::string();
    if (!visible_session.empty() && visible_session != SessionOf(contents)) {
      return;
    }
    tab_strip->ActivateTabAt(index);
    return;
  }
}

std::unique_ptr<content::WebContents> SessionManager::CreateAgentContents(
    const std::string& agent_id,
    const GURL& url,
    bool hidden) {
  content::WebContents::CreateParams create_params(
      profile_, content::SiteInstance::CreateForFixedStoragePartition(
                    profile_, url, registry_->PartitionConfig(agent_id)));
  create_params.initially_hidden = hidden;
  return content::WebContents::Create(create_params);
}

std::map<std::string, std::string> SessionManager::CaptureRestoreData(
    content::WebContents* contents) const {
  const std::string agent_id = ProfileRegistry::IdForConfig(
      contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig());
  if (agent_id.empty()) {
    if (const auto* session = Get(SessionOf(contents))) {
      // Inconsistent ownership is ambiguous, never ordinary history.
      return {{kRestoreAgent, session->agent}};
    }
    return {{kRestoreOrdinary, "true"}};
  }
  // Keep an ownership marker even when the identity cannot be restored.
  std::map<std::string, std::string> data = {{kRestoreAgent, agent_id}};
  const auto agent = registry_->Get(agent_id);
  if (agent && !agent->throwaway && !agent->created.is_null()) {
    data[kRestoreAgentCreated] = base::NumberToString(
        agent->created.ToDeltaSinceWindowsEpoch().InMicroseconds());
  }
  return data;
}

bool SessionManager::RestoreTabLease(
    content::WebContents* contents,
    const std::map<std::string, std::string>& data) {
  const auto id = data.find(kRestoreAgent);
  if (id == data.end()) {
    return true;
  }
  const auto agent = registry_->Get(id->second);
  const auto created = data.find(kRestoreAgentCreated);
  if (!registry_->StartupCleanupDone() || !agent || agent->throwaway ||
      agent->created.is_null() || created == data.end() ||
      created->second !=
          base::NumberToString(
              agent->created.ToDeltaSinceWindowsEpoch().InMicroseconds()) ||
      contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig() !=
          registry_->PartitionConfig(agent->id)) {
    return false;
  }
  // A historical tab never joins an existing session or its CDP connections.
  const std::string session_id = Open(agent->id).id;
  sessions_[session_id].close_with_last_tab = true;
  Lease(contents, session_id);
  return true;
}

void SessionManager::FinishRestoredTab(content::WebContents* contents) {
  const auto session_id = SessionOf(contents);
  if (!session_id.empty()) {
    AddToSessionGroup(contents->GetWeakPtr(), session_id);
    RecordRestoreData(contents);
  }
}

void SessionManager::RecordRestoreData(content::WebContents* contents,
                                       bool include_navigation) {
  if (contents->IsBeingDestroyed()) {
    return;
  }
  auto* helper = sessions::SessionTabHelper::FromWebContents(contents);
  auto* service = SessionServiceFactory::GetForProfileIfExisting(profile_);
  if (!helper || !service) {
    return;
  }
  for (const auto& [key, value] : CaptureRestoreData(contents)) {
    service->AddTabExtraData(helper->window_id(), helper->session_id(),
                             key.c_str(), value);
  }
  if (include_navigation) {
    const auto location = FindInTabStrips(contents);
    if (location.tab_strip) {
      service->TabRestored(contents,
                           location.tab_strip->IsTabPinned(location.index));
    }
  }
}

void SessionManager::ReleaseTab(content::WebContents* contents) {
  TabLocation location = FindInTabStrips(contents);
  if (location.tab_strip) {
    location.tab_strip->CloseWebContentsAt(location.index,
                                           TabCloseTypes::CLOSE_NONE);
  } else {
    contents->Close();
  }
}

void SessionManager::DiscardTab(content::WebContents* contents) {
  TabLocation location = FindInTabStrips(contents);
  if (location.tab_strip) {
    location.tab_strip->DetachAndDeleteWebContentsAt(location.index);
  } else {
    contents->Close();
  }
}

std::vector<content::WebContents*> SessionManager::TabsOf(
    const std::string& session_id) const {
  std::vector<content::WebContents*> tabs;
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    TabStripModel* tab_strip = browser->GetTabStripModel();
    if (!tab_strip || browser->GetProfile() != profile_) {
      continue;
    }
    for (int i = 0; i < tab_strip->count(); ++i) {
      content::WebContents* contents = tab_strip->GetWebContentsAt(i);
      if (SessionOf(contents) == session_id) {
        tabs.push_back(contents);
      }
    }
  }
  return tabs;
}

gfx::Size SessionManager::SetViewport(content::WebContents* contents,
                                      const gfx::Size& requested) {
  gfx::Size size(std::clamp(requested.width(), kMinViewport, kMaxViewport),
                 std::clamp(requested.height(), kMinViewport, kMaxViewport));
  if (AgentTabLease* lease = AgentTabLease::FromWebContents(contents)) {
    // Device emulation: holds for the active tab too.
    lease->set_viewport(size);
  }
  // Background tabs also get a view of that size (the active tab's view
  // follows the window).
  TabLocation location = FindInTabStrips(contents);
  if (!location.tab_strip ||
      location.tab_strip->active_index() != location.index) {
    contents->Resize(gfx::Rect(size));
  }
  return size;
}

network::mojom::CookieManager* SessionManager::CookieManagerOf(
    const std::string& session_id) {
  const Session* session = Get(session_id);
  if (!session) {
    return nullptr;
  }
  content::StoragePartition* partition = profile_->GetStoragePartition(
      registry_->PartitionConfig(session->agent), /*can_create=*/true);
  return partition ? partition->GetCookieManagerForBrowserProcess() : nullptr;
}

// static
std::optional<gfx::Size> SessionManager::ViewportOf(
    content::WebContents* contents) {
  AgentTabLease* lease = AgentTabLease::FromWebContents(contents);
  return lease ? lease->viewport() : std::nullopt;
}

// static
void SessionManager::PrepareCapture(content::WebContents* contents,
                                    base::OnceClosure done) {
  AgentTabLease* lease = AgentTabLease::FromWebContents(contents);
  content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
  if (lease && lease->viewport() && view &&
      view->GetViewBounds().size() != *lease->viewport()) {
    // Only the tab in front: nothing else resizes a background tab's view but
    // a capture that is still running.
    TabLocation location = FindInTabStrips(contents);
    if (location.tab_strip &&
        location.tab_strip->active_index() == location.index) {
      lease->RestoreViewport(std::move(done));
      return;
    }
  }
  std::move(done).Run();
}

// static
base::ScopedClosureRunner SessionManager::MarkCapturing(
    content::WebContents* contents) {
  AgentTabLease* lease = AgentTabLease::FromWebContents(contents);
  if (!lease) {
    return base::ScopedClosureRunner();
  }
  lease->count_capture(1);
  return base::ScopedClosureRunner(base::BindOnce(
      [](base::WeakPtr<content::WebContents> tab) {
        AgentTabLease* tab_lease =
            tab ? AgentTabLease::FromWebContents(tab.get()) : nullptr;
        if (tab_lease) {
          tab_lease->count_capture(-1);
        }
      },
      contents->GetWeakPtr()));
}

// static
bool SessionManager::IsCapturing(content::WebContents* contents) {
  AgentTabLease* lease = AgentTabLease::FromWebContents(contents);
  return lease && lease->capturing();
}

// static
std::string SessionManager::SessionOf(content::WebContents* contents) {
  AgentTabLease* lease = AgentTabLease::FromWebContents(contents);
  return lease ? lease->session_id() : std::string();
}

// static
content::WebContents* SessionManager::FindTab(const std::string& target_id) {
  return content::DevToolsAgentHost::GetWebContentsForId(target_id);
}

// static
std::string SessionManager::TargetIdOf(content::WebContents* contents) {
  return content::DevToolsAgentHost::GetOrCreateFor(contents)->GetId();
}

void SessionManager::OnTabOpened(const std::string& session_id,
                                 content::WebContents* new_contents) {
  if (!sessions_.contains(session_id) || !SessionOf(new_contents).empty()) {
    return;
  }
  Lease(new_contents, session_id);
  // The tab is inserted into the tab strip after this notification.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&SessionManager::AddToSessionGroup,
                     weak_factory_.GetWeakPtr(), new_contents->GetWeakPtr(),
                     session_id));
}

void SessionManager::Lease(content::WebContents* contents,
                           const std::string& session_id) {
  AgentTabLease::CreateForWebContents(contents, session_id,
                                      weak_factory_.GetWeakPtr());
  std::erase_if(leased_tabs_, [contents](const auto& tab) {
    return !tab || tab.get() == contents;
  });
  leased_tabs_.push_back(contents->GetWeakPtr());
  if (const Session* session = Get(session_id)) {
    ApplySessionSound(contents, session->muted);
  }
  RecordRestoreData(contents);
}

bool SessionManager::SetMuted(const std::string& session_id, bool muted) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return false;
  }
  it->second.muted = muted;
  std::erase_if(leased_tabs_, [](const auto& tab) { return !tab; });
  const auto tabs = leased_tabs_;
  for (const auto& tab : tabs) {
    if (tab && SessionOf(tab.get()) == session_id) {
      ApplySessionSound(tab.get(), muted);
    }
  }
  return true;
}

void SessionManager::CountLease(const std::string& session_id, int change) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return;
  }
  it->second.leased_tabs += change;
  if (it->second.leased_tabs == 0 && it->second.close_with_last_tab) {
    // Not while the tab is being destroyed.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SessionManager::CloseIfEmpty,
                                  weak_factory_.GetWeakPtr(), session_id));
  }
}

void SessionManager::CloseIfEmpty(const std::string& session_id) {
  const Session* session = Get(session_id);
  if (session && session->leased_tabs == 0 &&
      !browser_shutdown::IsTryingToQuit()) {
    Close(session_id);
  }
}

void SessionManager::AddToSessionGroup(
    base::WeakPtr<content::WebContents> contents,
    const std::string& session_id) {
  auto it = sessions_.find(session_id);
  if (!contents || it == sessions_.end()) {
    return;
  }
  const std::string& agent_id = it->second.agent;
  TabLocation location = FindInTabStrips(contents.get());
  if (!location.tab_strip) {
    return;
  }
  if (location.browser->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) {
    // Popup and app windows do not display tab groups. Watch the window so the
    // tab is regrouped when it moves on into a normal window.
    Observe(location.tab_strip);
    return;
  }
  TabStripModel* tab_strip = location.tab_strip;
  Observe(tab_strip);
  if (std::optional<tab_groups::TabGroupId> group =
          GroupOfAgentIn(agent_id, tab_strip)) {
    if (tab_strip->GetTabGroupForTab(location.index) != *group) {
      tab_strip->AddToExistingGroup({location.index}, *group);
    }
    return;
  }
  // No group in this window yet (or it closed): start one here. The agent's
  // groups in other windows stay its own.
  StartGroup(tab_strip, location.index, agent_id);
}

std::optional<tab_groups::TabGroupId> SessionManager::GroupOfAgentIn(
    const std::string& agent_id,
    const TabStripModel* tab_strip) const {
  for (const auto& [group, group_agent] : group_agents_) {
    if (group_agent == agent_id && FindGroup(group) == tab_strip) {
      return group;
    }
  }
  return std::nullopt;
}

void SessionManager::StartGroup(TabStripModel* tab_strip,
                                int index,
                                const std::string& agent_id) {
  std::optional<ProfileRegistry::Entry> agent = registry_->Get(agent_id);
  if (!agent) {
    return;
  }
  base::AutoReset<bool> applying(&applying_visuals_, true);
  tab_groups::TabGroupId new_group = tab_strip->AddToNewGroup({index});
  group_agents_.insert_or_assign(new_group, agent_id);
  tab_strip->ChangeTabGroupVisuals(
      new_group, tab_groups::TabGroupVisualData(base::UTF8ToUTF16(agent->name),
                                                agent->color));
}

void SessionManager::RefreshGroups(const std::string& agent_id) {
  std::optional<ProfileRegistry::Entry> agent = registry_->Get(agent_id);
  if (!agent) {
    return;
  }
  base::AutoReset<bool> applying(&applying_visuals_, true);
  for (const auto& [group, group_agent] : group_agents_) {
    TabStripModel* tab_strip =
        group_agent == agent_id ? FindGroup(group) : nullptr;
    if (!tab_strip) {
      continue;
    }
    // Keep the group's collapsed state: it lives in the same visual data, and
    // the default (expanded) would undo every collapse.
    tab_groups::TabGroupVisualData visuals(base::UTF8ToUTF16(agent->name),
                                           agent->color,
                                           tab_strip->IsGroupCollapsed(group));
    // Also unchanged visuals: the avatar may have changed, and this repaints
    // the group's header.
    tab_strip->ChangeTabGroupVisuals(group, visuals);
  }
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetProfile() != profile_) {
      continue;
    }
    auto* tab_strip = browser->GetTabStripModel();
    auto* contents = tab_strip ? tab_strip->GetActiveWebContents() : nullptr;
    if (contents &&
        ProfileRegistry::IdForConfig(
            contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig()) ==
            agent_id) {
      auto* window = BrowserWindow::FromBrowser(browser);
      if (!window) {
        continue;  // Still being created or already closing.
      }
      window->UpdateToolbar(contents);
      window->UpdateTitleBar();
    }
  }
}

void SessionManager::OnTabGroupChanged(const TabGroupChange& change) {
  if (applying_visuals_ || change.type != TabGroupChange::kVisualsChanged) {
    return;
  }
  std::string agent_id = AgentOfGroup(change.group);
  const TabGroupChange::VisualsChange* visuals = change.GetVisualsChange();
  if (agent_id.empty() || !visuals || !visuals->new_visuals) {
    return;
  }
  // Collapsing or expanding the group changes no identity.
  if (visuals->old_visuals &&
      visuals->old_visuals->title() == visuals->new_visuals->title() &&
      visuals->old_visuals->color() == visuals->new_visuals->color()) {
    return;
  }
  std::optional<ProfileRegistry::Entry> agent = registry_->Get(agent_id);
  if (!agent) {
    return;
  }
  // The user renamed or recolored the group: that's the agent's new
  // identity. An empty title isn't a name; the group gets the agent's back.
  std::string title = base::UTF16ToUTF8(visuals->new_visuals->title());
  ProfileRegistry::Identity identity;
  if (ProfileRegistry::CheckName(title).empty() && title != agent->name) {
    identity.name = title;
  }
  if (visuals->new_visuals->color() != agent->color) {
    identity.color = visuals->new_visuals->color();
  }
  if (identity.name || identity.color) {
    registry_->Update(agent_id, identity);
  }
  // Restore an emptied title once the tab strip has finished this change.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&SessionManager::RefreshGroups,
                                weak_factory_.GetWeakPtr(), agent_id));
}

void SessionManager::TabGroupedStateChanged(
    TabStripModel* tab_strip,
    std::optional<tab_groups::TabGroupId> old_group,
    std::optional<tab_groups::TabGroupId> new_group,
    tabs::TabHandle tab_handle) {
  tabs::TabInterface* tab = tab_handle.Get();
  if (!tab || !tab->GetContents()) {
    return;
  }
  if (!new_group) {
    // Out of an agent's group (a drag, or the tab strip's own ungroup):
    // decide once the tab strip has settled. Moving into another agent's
    // group also passes here first; the tab is grouped again by then.
    if (old_group && !AgentOfGroup(*old_group).empty() &&
        AgentOf(tab->GetContents()) == AgentOfGroup(*old_group)) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(&SessionManager::TakeBackIfUngrouped,
                         weak_factory_.GetWeakPtr(),
                         tab->GetContents()->GetWeakPtr(),
                         kTakeBackAttempts));
    }
    return;
  }
  std::string agent_id = AgentOfGroup(*new_group);
  if (agent_id.empty() || AgentOf(tab->GetContents()) == agent_id) {
    return;
  }
  // Not while the tab strip is mid-change.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&SessionManager::AdoptTab, weak_factory_.GetWeakPtr(),
                     tab->GetContents()->GetWeakPtr(), agent_id));
}

void SessionManager::TakeBackIfUngrouped(
    base::WeakPtr<content::WebContents> contents,
    int attempts_left) {
  if (!contents || SessionOf(contents.get()).empty()) {
    return;  // Closed, or already taken back.
  }
  TabLocation location = FindInTabStrips(contents.get());
  if (location.browser &&
      location.browser->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) {
    // Moving to a window without a tab strip is not a request to change jars.
    // Watch the window so the tab is regrouped when it moves on into a normal
    // window (OnTabStripModelChanged).
    Observe(location.tab_strip);
    return;
  }
  bool dragging = !location.tab_strip ||
                  (location.tab_strip->delegate() &&
                   !location.tab_strip->delegate()->IsTabStripEditable());
  if (dragging) {
    if (attempts_left > 0) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce(&SessionManager::TakeBackIfUngrouped,
                         weak_factory_.GetWeakPtr(), contents,
                         attempts_left - 1),
          kTakeBackRetryDelay);
    }
    return;
  }
  if (location.tab_strip->GetTabGroupForTab(location.index)) {
    return;  // Dropped back into a group (its own or another agent's).
  }
  TakeBackTab(contents.get());
}

void SessionManager::AdoptTab(base::WeakPtr<content::WebContents> contents,
                              const std::string& agent_id) {
  if (!contents || AgentOf(contents.get()) == agent_id) {
    return;
  }
  TabLocation location = FindInTabStrips(contents.get());
  TabStripModel* tab_strip = location.tab_strip;
  std::optional<tab_groups::TabGroupId> group =
      tab_strip ? tab_strip->GetTabGroupForTab(location.index) : std::nullopt;
  if (!group || AgentOfGroup(*group) != agent_id) {
    return;  // Moved out of the agent's group again.
  }
  const Session* session = LatestSession(agent_id);
  std::string session_id = session ? session->id : Open(agent_id).id;

  // Already in the agent's storage: just (re-)lease it.
  if (contents->GetPrimaryMainFrame()->GetStoragePartition() ==
      profile_->GetStoragePartition(registry_->PartitionConfig(agent_id),
                                    /*can_create=*/false)) {
    contents->RemoveUserData(AgentTabLease::UserDataKey());
    Lease(contents.get(), session_id);
    return;
  }

  // Reopen the page in the agent's storage. Browser pages (the New Tab page
  // and other WebUI) don't belong in agent storage: they become about:blank.
  GURL url = contents->GetLastCommittedURL();
  if (url.is_empty()) {
    // Still loading its first page (e.g. a link dropped into the group): that
    // page, as a new navigation. Not a POST (it would become a GET).
    // The virtual URL keeps a view-source: prefix, so that isn't opened as a
    // live page.
    content::NavigationEntry* pending =
        contents->GetController().GetPendingEntry();
    if (pending && contents->GetController().IsInitialBlankNavigation() &&
        !pending->GetHasPostData()) {
      url = pending->GetVirtualURL();
    }
  }
  if (!url.SchemeIsHTTPOrHTTPS()) {
    url = GURL(url::kAboutBlankURL);
  }
  bool active = tab_strip->active_index() == location.index;
  std::unique_ptr<content::WebContents> new_contents =
      CreateAgentContents(agent_id, url, /*hidden=*/!active);
  content::WebContents* adopted = new_contents.get();
  Lease(adopted, session_id);
  tab_strip->InsertWebContentsAt(
      location.index + 1, std::move(new_contents),
      active ? AddTabTypes::ADD_ACTIVE : AddTabTypes::ADD_NONE, *group);
  int old_index = tab_strip->GetIndexOfWebContents(contents.get());
  if (old_index != TabStripModel::kNoTab) {
    tab_strip->CloseWebContentsAt(old_index, TabCloseTypes::CLOSE_NONE);
  }
  content::NavigationController::LoadURLParams load_params(url);
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  adopted->GetController().LoadURLWithParams(load_params);
}

void SessionManager::HandTabToAgent(content::WebContents* contents,
                                    const std::string& agent_id) {
  std::optional<ProfileRegistry::Entry> agent = registry_->Get(agent_id);
  TabLocation location = FindInTabStrips(contents);
  if (!agent || !location.tab_strip || AgentOf(contents) == agent_id) {
    return;
  }
  TabStripModel* tab_strip = location.tab_strip;
  Observe(tab_strip);
  if (std::optional<tab_groups::TabGroupId> group =
          GroupOfAgentIn(agent_id, tab_strip)) {
    // TabGroupedStateChanged adopts it.
    tab_strip->AddToExistingGroup({location.index}, *group);
    return;
  }
  // The agent has no tabs in this window: the tab starts its group here.
  StartGroup(tab_strip, location.index, agent_id);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&SessionManager::AdoptTab, weak_factory_.GetWeakPtr(),
                     contents->GetWeakPtr(), agent_id));
}

void SessionManager::TakeBackTab(content::WebContents* contents) {
  TabLocation location = FindInTabStrips(contents);
  if (!location.tab_strip || SessionOf(contents).empty()) {
    return;
  }
  TabStripModel* tab_strip = location.tab_strip;
  // Out of the agent's group first: the new tab must not land inside it.
  if (tab_strip->GetTabGroupForTab(location.index)) {
    tab_strip->RemoveFromGroup({location.index});
  }
  int index = tab_strip->GetIndexOfWebContents(contents);
  if (index == TabStripModel::kNoTab) {
    return;
  }
  bool active = tab_strip->active_index() == index;
  GURL url = contents->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS()) {
    url = GURL(url::kAboutBlankURL);
  }
  content::WebContents::CreateParams create_params(profile_);
  create_params.initially_hidden = !active;
  std::unique_ptr<content::WebContents> new_contents =
      content::WebContents::Create(create_params);
  content::WebContents* user_tab = new_contents.get();
  tab_strip->InsertWebContentsAt(
      index + 1, std::move(new_contents),
      active ? AddTabTypes::ADD_ACTIVE : AddTabTypes::ADD_NONE, std::nullopt);
  ReleaseTab(contents);
  content::NavigationController::LoadURLParams load_params(url);
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  user_tab->GetController().LoadURLWithParams(load_params);
}

std::string SessionManager::AgentOf(content::WebContents* contents) const {
  const Session* session = Get(SessionOf(contents));
  return session ? session->agent : std::string();
}

const Session* SessionManager::LatestSession(
    const std::string& agent_id) const {
  const Session* latest = nullptr;
  for (const auto& [id, session] : sessions_) {
    if (session.agent == agent_id &&
        (!latest || session.opened > latest->opened)) {
      latest = &session;
    }
  }
  return latest;
}

void SessionManager::OnTabStripModelChanged(
    TabStripModel* tab_strip,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (change.type() == TabStripModelChange::kInserted) {
    for (const auto& inserted : change.GetInsert()->contents) {
      RecordRestoreData(inserted.contents);
    }
  }
  if (selection.active_tab_changed() && selection.new_contents) {
    const std::string session_id = SessionOf(selection.new_contents);
    if (!session_id.empty()) {
      Touch(session_id);
    }
  }
  if (change.type() != TabStripModelChange::kRemoved) {
    return;
  }
  // A leased tab leaving a popup or app window for another window (e.g. back
  // into a normal one, or a popup opened as a tab): regroup it once it has
  // landed. Normal-window moves keep their ungroup/take-back semantics.
  bool from_normal_window = true;
  for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetTabStripModel() == tab_strip) {
      from_normal_window =
          browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
      break;
    }
  }
  if (from_normal_window) {
    return;
  }
  for (const auto& removed : change.GetRemove()->contents) {
    if (removed.remove_reason != TabRemovedReason::kInsertedIntoOtherTabStrip ||
        !removed.contents) {
      continue;
    }
    std::string session_id = SessionOf(removed.contents);
    if (session_id.empty()) {
      continue;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SessionManager::AddToSessionGroup,
                                  weak_factory_.GetWeakPtr(),
                                  removed.contents->GetWeakPtr(), session_id));
  }
}

void SessionManager::OnTabStripModelDestroyed(TabStripModel* tab_strip) {
  observed_.erase(tab_strip);
}

void SessionManager::Observe(TabStripModel* tab_strip) {
  if (observed_.insert(tab_strip).second) {
    tab_strip->AddObserver(this);
  }
}

std::string SessionManager::AgentOfGroup(
    const tab_groups::TabGroupId& group) const {
  auto it = group_agents_.find(group);
  return it == group_agents_.end() ? std::string() : it->second;
}

TabStripModel* SessionManager::FindGroup(
    const tab_groups::TabGroupId& group) const {
  for (TabStripModel* tab_strip : observed_) {
    if (tab_strip->group_model() &&
        tab_strip->group_model()->ContainsTabGroup(group)) {
      return tab_strip;
    }
  }
  return nullptr;
}

}  // namespace shuttle
