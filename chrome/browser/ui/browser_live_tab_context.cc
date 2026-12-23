// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/browser_live_tab_context.h"

#include <memory>
#include <numeric>
#include <optional>
#include <utility>

#include "base/check_deref.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/to_string.h"
#include "base/token.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/performance_manager/public/background_tab_loading_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service_utils.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/shuttle/agent_restore_data.h"
#include "chrome/browser/shuttle/session_manager.h"
#include "chrome/browser/shuttle/shuttle_service.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tab_strip_model_delegate.h"
#include "chrome/browser/ui/browser_tabrestore.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_features.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/sessions/session_tab_group_utils.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_selection_state.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/window_metadata/window_metadata_controller.h"
#include "components/sessions/content/content_live_tab.h"
#include "components/sessions/content/content_platform_specific_tab_data.h"
#include "components/sessions/core/live_tab_context.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/session_types.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/session_storage_namespace_handle.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/mojom/window_show_state.mojom.h"

using content::NavigationController;
using content::SessionStorageNamespaceHandle;
using content::WebContents;

namespace {

// |app_name| can could be for an app that has been uninstalled. In that
// case we don't want to open an app window. Note that |app_name| is also used
// for other types of windows like dev tools and we always want to open an
// app window in those cases.
bool ShouldCreateAppWindowForAppName(Profile* profile,
                                     const std::string& app_name) {
  if (app_name.empty()) {
    return false;
  }

  // Platform apps and web apps (whose app names are prefixed with "_crx_") are
  // not supported in this build, so never restore an app window for them.
  // (|app_name| could also be for a devtools window.)
  return !base::StartsWith(app_name, "_crx_");
}

sessions::LiveTabContext* GetLiveTabContext(BrowserWindowInterface* browser) {
  return browser && !browser->IsDeleteScheduled()
             ? BrowserLiveTabContext::From(browser)
             : nullptr;
}

}  // namespace

DEFINE_USER_DATA(BrowserLiveTabContext);

// static
BrowserLiveTabContext* BrowserLiveTabContext::From(
    BrowserWindowInterface* browser) {
  return Get(browser->GetUnownedUserDataHost());
}

BrowserLiveTabContext::BrowserLiveTabContext(BrowserWindowInterface* browser,
                                             TabStripModel* tab_strip_model,
                                             Profile* profile,
                                             ui::BaseWindow* base_window,
                                             BrowserWindowInterface::Type type,
                                             const std::string& app_name,
                                             SessionID session_id)
    : scoped_unowned_user_data_(browser->GetUnownedUserDataHost(), *this),
      browser_(CHECK_DEREF(browser)),
      tab_strip_model_(CHECK_DEREF(tab_strip_model)),
      profile_(CHECK_DEREF(profile)),
      base_window_(CHECK_DEREF(base_window)),
      window_type_(WindowTypeForBrowserType(type)),
      app_name_(app_name),
      session_id_(session_id) {}

BrowserLiveTabContext::~BrowserLiveTabContext() {
  sessions::TabRestoreService* tab_restore_service =
      TabRestoreServiceFactory::GetForProfile(&profile_.get());
  if (tab_restore_service) {
    tab_restore_service->BrowserClosed(this);
  }
}

void BrowserLiveTabContext::ShowBrowserWindow() {
  base_window_->Show();
}

SessionID BrowserLiveTabContext::GetSessionID() const {
  return session_id_;
}

sessions::SessionWindow::WindowType BrowserLiveTabContext::GetWindowType()
    const {
  return window_type_;
}

int BrowserLiveTabContext::GetTabCount() const {
  return tab_strip_model_->count();
}

int BrowserLiveTabContext::GetSelectedIndex() const {
  return tab_strip_model_->active_index();
}

std::string BrowserLiveTabContext::GetAppName() const {
  return app_name_;
}

std::string BrowserLiveTabContext::GetUserTitle() const {
  return WindowMetadataController::From(&*browser_)->user_title();
}

sessions::LiveTab* BrowserLiveTabContext::GetLiveTabAt(int index) const {
  return sessions::ContentLiveTab::GetOrCreateForWebContents(
      tab_strip_model_->GetWebContentsAt(index));
}

sessions::LiveTab* BrowserLiveTabContext::GetActiveLiveTab() const {
  return sessions::ContentLiveTab::GetOrCreateForWebContents(
      tab_strip_model_->GetActiveWebContents());
}

std::map<std::string, std::string> BrowserLiveTabContext::GetExtraDataForTab(
    int index) const {
  if (auto* service = shuttle::ShuttleService::Get(&profile_.get())) {
    return service->sessions().CaptureRestoreData(
        tab_strip_model_->GetWebContentsAt(index));
  }
  return {};
}

std::map<std::string, std::string>
BrowserLiveTabContext::GetExtraDataForWindow() const {
  std::map<std::string, std::string> data;

  if (base::FeatureList::IsEnabled(features::kTabGroupsFocusing)) {
    if (std::optional<tab_groups::TabGroupId> focused_group =
            session_tab_group_utils::GetPersistableFocusedGroup(
                *tab_strip_model_)) {
      data[tabs::TabStripModelSelectionState::kFocusedTabGroupIdKey] =
          focused_group->ToString();
    }
  }

  return data;
}

std::optional<tab_groups::TabGroupId> BrowserLiveTabContext::GetTabGroupForTab(
    int index) const {
  return tab_strip_model_->GetTabGroupForTab(index);
}

std::optional<split_tabs::SplitTabId> BrowserLiveTabContext::GetSplitForTab(
    int index) const {
  return tab_strip_model_->GetSplitForTab(index);
}

const tab_groups::TabGroupVisualData*
BrowserLiveTabContext::GetVisualDataForGroup(
    const tab_groups::TabGroupId& group) const {
  TabGroupModel* group_model = tab_strip_model_->group_model();
  CHECK(group_model);
  TabGroup* tab_group = group_model->GetTabGroup(group);
  CHECK(tab_group);
  return tab_group->visual_data();
}

const split_tabs::SplitTabVisualData*
BrowserLiveTabContext::GetVisualDataForSplit(
    const split_tabs::SplitTabId& split_id) const {
  if (!tab_strip_model_->ContainsSplit(split_id)) {
    return nullptr;
  }
  auto* split_data = tab_strip_model_->GetSplitData(split_id);
  return split_data ? split_data->visual_data() : nullptr;
}

const std::optional<base::Uuid>
BrowserLiveTabContext::GetSavedTabGroupIdForGroup(
    const tab_groups::TabGroupId& group) const {
  // Saved tab groups do not exist in this fork.
  return std::nullopt;
}

const std::optional<tab_groups::TabGroupId>
BrowserLiveTabContext::GetGroupIdForSavedGroup(const base::Uuid& saved) const {
  return std::nullopt;
}

bool BrowserLiveTabContext::IsEphemeralTabGroup(
    const tab_groups::TabGroupId& group) const {
  return tab_strip_model_->IsEphemeralTabGroup(group);
}

bool BrowserLiveTabContext::IsTabPinned(int index) const {
  return tab_strip_model_->IsTabPinned(index);
}

void BrowserLiveTabContext::SetVisualDataForGroup(
    const tab_groups::TabGroupId& group,
    const tab_groups::TabGroupVisualData& visual_data) {
  TabGroupModel* group_model = tab_strip_model_->group_model();
  CHECK(group_model);
  // Agent identity owns current group visuals. Old history must not rename it.
  if (auto* service = shuttle::ShuttleService::Get(&profile_.get());
      service && !service->AgentOfGroup(group).empty()) {
    return;
  }
  if (!group_model->ContainsTabGroup(group)) {
    return;
  }
  tab_strip_model_->ChangeTabGroupVisuals(group, std::move(visual_data));
}

const std::optional<tab_groups::TabGroupId>
BrowserLiveTabContext::GetInitialFocusedTabGroup() const {
  if (!base::FeatureList::IsEnabled(features::kTabGroupsFocusing) ||
      !tab_strip_model_->SupportsTabGroups()) {
    return std::nullopt;
  }
  BrowserInitState* browser_init_state = BrowserInitState::From(&*browser_);
  CHECK(browser_init_state);
  return browser_init_state->initial_focused_tab_group_id();
}

void BrowserLiveTabContext::SetFocusedTabGroup(
    const tab_groups::TabGroupId& group) {
  if (!base::FeatureList::IsEnabled(features::kTabGroupsFocusing) ||
      !tab_strip_model_->SupportsTabGroups()) {
    return;
  }
  if (tab_strip_model_->group_model()->ContainsTabGroup(group)) {
    tab_strip_model_->EnterFocusMode(group);
  }
}

const gfx::Rect BrowserLiveTabContext::GetRestoredBounds() const {
  return base_window_->GetRestoredBounds();
}

ui::mojom::WindowShowState BrowserLiveTabContext::GetRestoredState() const {
  return base_window_->GetRestoredState();
}

std::string BrowserLiveTabContext::GetWorkspace() const {
  return BrowserWindow::FromBrowser(&browser_.get())->GetWorkspace();
}

sessions::LiveTab* BrowserLiveTabContext::AddRestoredTab(
    const sessions::tab_restore::Tab& tab,
    int tab_index,
    bool select,
    bool is_restoring_group_or_window,
    sessions::tab_restore::Type original_session_type) {
  if (!chrome::CanRestoreTab(&profile_.get(), tab.extra_data,
                             tab.group.has_value())) {
    return nullptr;
  }
  SessionStorageNamespaceHandle* storage_namespace =
      tab.platform_data
          ? static_cast<const sessions::ContentPlatformSpecificTabData*>(
                tab.platform_data.get())
                ->session_storage_namespace()
          : nullptr;

  // If the browser does not support tabs groups, restore the grouped tab as a
  // normal tab instead. See crbug.com/368139715.
  std::optional<tab_groups::TabGroupId> group_id =
      tab_strip_model_->SupportsTabGroups() ? tab.group : std::nullopt;
  if (!group_id.has_value() && tab.ephemeral_group.has_value() &&
      tab_strip_model_->SupportsTabGroups() &&
      tab_strip_model_->group_model() &&
      tab_strip_model_->group_model()->ContainsTabGroup(*tab.ephemeral_group)) {
    group_id = tab.ephemeral_group;
  }
  content::WebContents* web_contents = nullptr;

  BrowserWindowInterface* const browser = &*browser_;
  web_contents = chrome::AddRestoredTab(
      browser, tab.navigations, tab_index, tab.normalized_navigation_index(),
      tab.extension_app_id, group_id, select, tab.pinned, base::TimeTicks(),
      base::Time(), storage_namespace, tab.user_agent_override, tab.extra_data,
      /*from_session_restore=*/false, /*is_active_browser=*/std::nullopt);

  if (web_contents && !tab.extra_data.contains(shuttle::kRestoreAgent) &&
      group_id.has_value() && tab.group_visual_data.has_value()) {
    BrowserLiveTabContext::From(browser)->SetVisualDataForGroup(
        group_id.value(), tab.group_visual_data.value());
  }

  if (!web_contents) {
    return nullptr;  // Deleted, recreated or unidentifiable agent entry.
  }

  if (performance_manager::policies::CanScheduleLoadForRestoredTabs()) {
    performance_manager::policies::ScheduleLoadForRestoredTabs({web_contents});
  } else {
    // Load the tab manually if there's no BackgroundTabLoadingPolicy.
    web_contents->GetController().LoadIfNecessary();
  }
  return sessions::ContentLiveTab::GetOrCreateForWebContents(web_contents);
}

sessions::LiveTab* BrowserLiveTabContext::ReplaceRestoredTab(
    const sessions::tab_restore::Tab& tab) {
  const sessions::tab_restore::PlatformSpecificTabData* tab_platform_data =
      tab.platform_data.get();
  SessionStorageNamespaceHandle* storage_namespace =
      tab_platform_data
          ? static_cast<const sessions::ContentPlatformSpecificTabData*>(
                tab_platform_data)
                ->session_storage_namespace()
          : nullptr;

  if (!chrome::CanRestoreTab(&profile_.get(), tab.extra_data,
                             tab.group.has_value())) {
    return nullptr;
  }
  WebContents* web_contents = chrome::ReplaceRestoredTab(
      &*browser_, tab.navigations, tab.normalized_navigation_index(),
      tab.extension_app_id, storage_namespace, tab.user_agent_override,
      tab.extra_data, false /* from_session_restore */, tab.pinned);
  return web_contents
             ? sessions::ContentLiveTab::GetOrCreateForWebContents(web_contents)
             : nullptr;
}

void BrowserLiveTabContext::ReconstructSplit(
    sessions::LiveTab* leading_tab,
    sessions::LiveTab* trailing_tab,
    split_tabs::SplitTabId split_id,
    const split_tabs::SplitTabVisualData& visual_data) {
  auto* leading_content_tab =
      static_cast<sessions::ContentLiveTab*>(leading_tab);
  auto* trailing_content_tab =
      static_cast<sessions::ContentLiveTab*>(trailing_tab);

  // Tabs of different owners (agents or the user) stay apart.
  if (auto* service = shuttle::ShuttleService::Get(&profile_.get());
      service &&
      service->AgentOfTab(&leading_content_tab->GetWebContents()) !=
          service->AgentOfTab(&trailing_content_tab->GetWebContents())) {
    return;
  }

  const int leading_index = tab_strip_model_->GetIndexOfWebContents(
      &leading_content_tab->GetWebContents());
  const int trailing_index = tab_strip_model_->GetIndexOfWebContents(
      &trailing_content_tab->GetWebContents());

  // When restoring a window or group whose Saved Tab Group is already open,
  // `AddRestoredTab()` moves the live group (and any active split within it)
  // as-is. Do not attempt to recreate a split if either tab is already split.
  if (leading_index != TabStripModel::kNoTab &&
      trailing_index != TabStripModel::kNoTab &&
      !tab_strip_model_->GetTabAtIndex(leading_index)->IsSplit() &&
      !tab_strip_model_->GetTabAtIndex(trailing_index)->IsSplit()) {
    tab_strip_model_->RestoreSplit(split_id, {leading_index, trailing_index},
                                   visual_data);
  }
}

void BrowserLiveTabContext::CloseTab() {
  chrome::CloseTab(&*browser_);
}

// static
sessions::LiveTabContext* BrowserLiveTabContext::Create(
    Profile* profile,
    sessions::SessionWindow::WindowType type,
    const std::string& app_name,
    const gfx::Rect& bounds,
    ui::mojom::WindowShowState show_state,
    const std::string& workspace,
    const std::string& user_title,
    const std::map<std::string, std::string>& extra_data) {
  std::unique_ptr<BrowserWindowCreateParams> create_params;
  if (ShouldCreateAppWindowForAppName(profile, app_name)) {
    // Only trusted app popup windows should ever be restored.
    if (type == sessions::SessionWindow::TYPE_APP_POPUP) {
      create_params = std::make_unique<BrowserWindowCreateParams>(
          BrowserWindowCreateParams::CreateForAppPopup(
              app_name, /*trusted_source=*/true, bounds, profile,
              /*user_gesture=*/true));
    } else {
      create_params = std::make_unique<BrowserWindowCreateParams>(
          BrowserWindowCreateParams::CreateForApp(
              app_name, /*trusted_source=*/true, bounds, profile,
              /*user_gesture=*/true));
    }
  } else {
    create_params = std::make_unique<BrowserWindowCreateParams>(
        BrowserWindowCreateParams(profile, true));
    create_params->initial_bounds = bounds;
  }

  create_params->initial_show_state = show_state;
  create_params->initial_workspace = workspace;
  create_params->user_title = user_title;

  if (base::FeatureList::IsEnabled(features::kTabGroupsFocusing)) {
    auto it = extra_data.find(
        tabs::TabStripModelSelectionState::kFocusedTabGroupIdKey);
    if (it != extra_data.end()) {
      std::optional<base::Token> token = base::Token::FromString(it->second);
      if (token.has_value()) {
        create_params->focused_tab_group_id =
            tab_groups::TabGroupId::FromRawToken(*token);
      }
    }
  }

  BrowserWindowInterface* browser =
      CreateBrowserWindow(std::move(*create_params));

  return BrowserLiveTabContext::From(browser);
}

// static
sessions::LiveTabContext* BrowserLiveTabContext::FindContextForWebContents(
    const WebContents* contents) {
  BrowserWindowInterface* const browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
  return GetLiveTabContext(browser);
}

// static
sessions::LiveTabContext* BrowserLiveTabContext::FindContextWithID(
    SessionID desired_id) {
  BrowserWindowInterface* const browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithID(desired_id);
  return GetLiveTabContext(browser);
}

// static
sessions::LiveTabContext* BrowserLiveTabContext::FindContextWithGroup(
    tab_groups::TabGroupId group,
    Profile* profile) {
  CHECK(profile);
  BrowserWindowInterface* target_browser = nullptr;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        TabStripModel* const tab_strip_model = browser->GetTabStripModel();
        if (tab_strip_model->group_model() &&
            tab_strip_model->group_model()->ContainsTabGroup(group)) {
          target_browser = browser;
        }
        return !target_browser;
      });
  return GetLiveTabContext(target_browser);
}
