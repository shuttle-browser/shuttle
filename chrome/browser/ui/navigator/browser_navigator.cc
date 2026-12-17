// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/navigator/browser_navigator.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/feature_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/notimplemented.h"
#include "base/notreached.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "build/build_config.h"
#include "chrome/browser/browser_about_handler.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/renderer_host/chrome_navigation_ui_data.h"
#include "chrome/browser/shuttle/agent_partition.h"
#include "chrome/browser/shuttle/home_tab.h"
#include "chrome/browser/shuttle/session_manager.h"
#include "chrome/browser/shuttle/shuttle_service.h"
#include "chrome/browser/tab_contents/tab_util.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_ui_controller/browser_ui_controller.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/location_bar/location_bar.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/navigator/browser_navigator_params_utils.h"
#include "chrome/browser/ui/singleton_tabs.h"
#include "chrome/browser/ui/status_bubble.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/window_feature_controller/window_feature_controller.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/webui_url_constants.h"
#include "components/captive_portal/core/buildflags.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/no_state_prefetch/browser/no_state_prefetch_manager.h"
#include "components/policy/core/common/policy_pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_url_handler.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/permission_controller.h"
#include "content/public/browser/permission_descriptor_util.h"
#include "content/public/browser/picture_in_picture_window_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/render_view_host.h"
#include "content/public/browser/site_isolation_policy.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/web_contents.h"
#include "extensions/buildflags/buildflags.h"
#include "third_party/blink/public/common/features_generated.h"
#include "third_party/blink/public/common/permissions/permission_utils.h"
#include "third_party/blink/public/mojom/window_features/window_features.mojom.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "url/url_constants.h"

#if BUILDFLAG(IS_ANDROID)
#error This file should only be included on desktop.
#endif  // BUILDFLAG(IS_ANDROID)

#if BUILDFLAG(IS_CHROMEOS)
#include "ash/multi_user/multi_user_window_manager.h"
#include "ash/shell.h"
#include "chrome/browser/ash/boca/on_task/on_task_locked_controller.h"
#include "chrome/browser/ui/ash/system_web_apps/system_web_app_ui_utils.h"
#include "chrome/browser/ui/chromeos/locked_state/locked_state_controller.h"
#include "components/account_id/account_id.h"
#include "content/public/browser/global_routing_id.h"
#include "services/network/public/mojom/web_sandbox_flags.mojom.h"
#endif

#if defined(USE_AURA)
#include "ui/aura/window.h"
#endif

#if BUILDFLAG(ENABLE_CAPTIVE_PORTAL_DETECTION)
#include "components/captive_portal/content/captive_portal_tab_helper.h"
#endif

using content::GlobalRequestID;
using content::NavigationController;
using content::WebContents;
using WebExposedIsolationLevel = content::WebExposedIsolationLevel;

namespace {

struct AdditionalParams {
  bool tab_modal_popup = false;
};

// Returns true if |params.browser| exists and can open a new tab for
// |params.url|. Not all browsers support multiple tabs, such as app frames and
// popups. TYPE_APP will open a new tab if the browser was launched from a
// template, otherwise only if the URL is within the app scope.
bool WindowCanOpenTabs(const NavigateParams& params) {
  if (!params.browser) {
    return false;
  }

  return WindowFeatureController::From(params.browser)
             ->CanSupportWindowFeature(
                 WindowFeatureController::WindowFeature::kFeatureTabStrip) ||
         params.browser->tab_strip_model()->empty();
}

// Creates a new normal Browser window for |profile| if allowed.
BrowserWindowInterface* CreateNormalBrowserForNavigation(
    Profile* profile,
    bool user_gesture,
    bool should_trigger_session_restore) {
  if (GetBrowserWindowCreationStatusForProfile(*profile) !=
      BrowserWindowInterface::CreationStatus::kOk) {
    return nullptr;
  }
  BrowserWindowCreateParams params(profile, user_gesture);
  params.should_trigger_session_restore = should_trigger_session_restore;
  return CreateBrowserWindow(std::move(params));
}

// Finds an existing Browser compatible with |profile|, making a new one if no
// such Browser is located.
BrowserWindowInterface* GetOrCreateBrowser(
    Profile* profile,
    bool user_gesture,
    bool should_trigger_session_restore) {
  BrowserWindowInterface* browser =
      ProfileBrowserCollection::GetForProfile(profile)->FindTabbedBrowser();
  return browser ? browser
                 : CreateNormalBrowserForNavigation(
                       profile, user_gesture, should_trigger_session_restore);
}

// Change some of the navigation parameters based on the particular URL.
// Returns true on success. Otherwise, if changing params leads the browser
// into an erroneous state, returns false.
bool AdjustNavigateParamsForURL(NavigateParams* params) {
  // Nothing to adjust: chrome:// pages are allowed in OTR profiles.
  return true;
}

BrowserWindowCreateParams::ValueSpecified GetOriginSpecified(
    const NavigateParams& params) {
  return params.window_features.has_x && params.window_features.has_y
             ? BrowserWindowCreateParams::ValueSpecified::kSpecified
             : BrowserWindowCreateParams::ValueSpecified::kUnspecified;
}

// The range, in percent, to which the "splitsize" window feature is clamped.
// This keeps either side of the split from being made too small to use. It
// matches the minimum size percentage enforced by MultiContentsView.
constexpr int kMinWindowOpenSplitSizePercent = 10;
constexpr int kMaxWindowOpenSplitSizePercent = 90;

// Converts the split tab hints from window.open() into split visual data.
// Sets `new_tab_first` to true if the new tab should be the first (left or top)
// tab in the split.
split_tabs::SplitTabVisualData GetWindowOpenSplitTabVisualData(
    const blink::mojom::WindowFeatures& window_features,
    bool& new_tab_first) {
  CHECK(base::FeatureList::IsEnabled(blink::features::kWindowOpenSplitTab));
  CHECK(window_features.is_split);

  const blink::mojom::SplitTabPosition position =
      window_features.split_position;
  const split_tabs::SplitTabLayout layout =
      (position == blink::mojom::SplitTabPosition::kTop ||
       position == blink::mojom::SplitTabPosition::kBottom)
          ? split_tabs::SplitTabLayout::kStacked
          : split_tabs::SplitTabLayout::kSideBySide;
  // The default (unspecified) position puts the new tab on the right.
  new_tab_first = position == blink::mojom::SplitTabPosition::kLeft ||
                  position == blink::mojom::SplitTabPosition::kTop;

  // `split_size` is the new tab's share of the split, while the visual data's
  // ratio is the first tab's share.
  double new_tab_ratio = 0.5;
  if (window_features.split_size.has_value()) {
    new_tab_ratio = std::clamp(static_cast<int>(*window_features.split_size),
                               kMinWindowOpenSplitSizePercent,
                               kMaxWindowOpenSplitSizePercent) /
                    100.0;
  }
  return split_tabs::SplitTabVisualData(
      layout, new_tab_first ? new_tab_ratio : 1.0 - new_tab_ratio);
}

// Returns a Browser and tab index. The browser can host the navigation or
// tab addition specified in |params|.  This might just return the same
// Browser specified in |params|, or some other if that Browser is deemed
// incompatible. The tab index will be -1 unless a singleton or tab switch
// was requested, in which case it might be the target tab index, or -1
// if not found.
std::tuple<BrowserWindowInterface*, int> GetBrowserAndTabForDisposition(
    const NavigateParams& params,
    const AdditionalParams& additional_params) {
  Profile* profile = params.initiating_profile;
  const bool should_trigger_session_restore =
      params.should_trigger_session_restore;

  switch (params.disposition) {
    case ui::mojom::WindowOpenDisposition::kSwitchToTab: {
      std::pair<BrowserWindowInterface*, int> browser_and_index =
          GetIndexAndBrowserOfMatchingTab(profile, params);
      if (browser_and_index.first) {
        return browser_and_index;
      }
    }
      [[fallthrough]];
    case ui::mojom::WindowOpenDisposition::kCurrentTab:
      if (params.browser) {
        return {params.browser, -1};
      }
      // Find a compatible window and re-execute this command in it. Otherwise
      // re-run with NEW_WINDOW.
      return {GetOrCreateBrowser(profile, params.user_gesture,
                                 should_trigger_session_restore),
              -1};
    case ui::mojom::WindowOpenDisposition::kSingletonTab: {
      // If we have a browser window, check it first.
      if (params.browser) {
        int index = GetIndexOfExistingTabMatchingURL(params.browser, params);
        if (index >= 0) {
          return {params.browser, index};
        }
      }
      // If we don't have a a window, or if this window can't open tabs, then
      // it would load in a random window, potentially opening a second copy.
      // Instead, make an extra effort to see if there's an already open copy.
      if (!WindowCanOpenTabs(params)) {
        std::pair<BrowserWindowInterface*, int> browser_and_index =
            GetIndexAndBrowserOfMatchingTab(profile, params);
        if (browser_and_index.first) {
          return browser_and_index;
        }
      }
    }
      [[fallthrough]];
    case ui::mojom::WindowOpenDisposition::kNewForegroundTab:
    case ui::mojom::WindowOpenDisposition::kNewBackgroundTab:
    case ui::mojom::WindowOpenDisposition::kNewSplitView:
      // See if we can open the tab in the window this navigator is bound to.
      if (WindowCanOpenTabs(params)) {
        return {params.browser, -1};
      }

      // Find a compatible window and re-execute this command in it. Otherwise
      // re-run with NEW_WINDOW.
      return {GetOrCreateBrowser(profile, params.user_gesture,
                                 should_trigger_session_restore),
              -1};
    case ui::mojom::WindowOpenDisposition::kNewPictureInPicture:
      // Picture-in-picture windows are not supported in Shuttle.
      return {nullptr, -1};
    case ui::mojom::WindowOpenDisposition::kNewPopup: {
      // Make a new popup window.
      // Coerce app-style if |source| represents an app.
      std::string app_name;
      if (params.browser && !BrowserInitState::From(params.browser)
                                 ->create_params()
                                 .app_name.empty()) {
        app_name =
            BrowserInitState::From(params.browser)->create_params().app_name;
      }
      if (GetBrowserWindowCreationStatusForProfile(*profile) !=
          BrowserWindowInterface::CreationStatus::kOk) {
        return {nullptr, -1};
      }
      bool always_on_top = false;
      if (params.window_features.always_on_top && params.source_contents) {
        content::RenderFrameHost* opener_rfh =
            params.source_contents->GetPrimaryMainFrame();
        if (opener_rfh) {
          content::PermissionController* permission_controller =
              opener_rfh->GetBrowserContext()->GetPermissionController();
          if (permission_controller &&
              permission_controller->GetPermissionStatusForCurrentDocument(
                  content::PermissionDescriptorUtil::
                      CreatePermissionDescriptorForPermissionType(
                          blink::PermissionType::WINDOW_MANAGEMENT),
                  opener_rfh) == blink::mojom::PermissionStatus::GRANTED) {
            always_on_top = true;
          }
        }
      }
      if (app_name.empty()) {
        BrowserWindowCreateParams browser_params(
            always_on_top ? BrowserWindowInterface::TYPE_FLOATING
                          : BrowserWindowInterface::TYPE_POPUP,
            profile, params.user_gesture);
        browser_params.is_trusted_source = params.trusted_source;
        browser_params.initial_bounds = params.window_features.bounds;
        browser_params.initial_origin_specified = GetOriginSpecified(params);
        browser_params.can_maximize = !additional_params.tab_modal_popup;
        browser_params.can_fullscreen = !additional_params.tab_modal_popup;
        browser_params.should_trigger_session_restore =
            should_trigger_session_restore;
        return {CreateBrowserWindow(std::move(browser_params)), -1};
      }
      BrowserWindowCreateParams browser_params =
          BrowserWindowCreateParams::CreateForAppPopup(
              app_name, params.trusted_source, params.window_features.bounds,
              profile, params.user_gesture);
      browser_params.initial_origin_specified = GetOriginSpecified(params);
      browser_params.should_trigger_session_restore =
          should_trigger_session_restore;
      return {CreateBrowserWindow(std::move(browser_params)), -1};
    }
    case ui::mojom::WindowOpenDisposition::kNewWindow:
      // Make a new normal browser window.
      return {CreateNormalBrowserForNavigation(profile, params.user_gesture,
                                               should_trigger_session_restore),
              -1};
    case ui::mojom::WindowOpenDisposition::kOffTheRecord:
      // Incognito windows are not supported.
      return {nullptr, -1};
    // The following types result in no navigation.
    case ui::mojom::WindowOpenDisposition::kSaveToDisk:
    case ui::mojom::WindowOpenDisposition::kIgnoreAction:
      return {nullptr, -1};
    default:
      NOTREACHED();
  }
}

// Fix disposition and other parameter values depending on prevailing
// conditions.
void NormalizeDisposition(NavigateParams* params) {
  // Calculate the `ui::mojom::WindowOpenDisposition` if necessary.
  if (params->browser && params->browser->GetTabStripModel()->empty() &&
      (params->disposition ==
           ui::mojom::WindowOpenDisposition::kNewBackgroundTab ||
       params->disposition == ui::mojom::WindowOpenDisposition::kCurrentTab ||
       params->disposition == ui::mojom::WindowOpenDisposition::kSingletonTab ||
       params->disposition ==
           ui::mojom::WindowOpenDisposition::kNewSplitView)) {
    params->disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  }
  if (params->disposition == ui::mojom::WindowOpenDisposition::kNewSplitView &&
      (!params->user_gesture || !params->original_user_gesture)) {
    params->disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  }
  if (params->browser && params->browser->GetProfile()->IsOffTheRecord() &&
      params->disposition == ui::mojom::WindowOpenDisposition::kOffTheRecord) {
    params->disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  }
  if (!params->source_contents &&
      params->disposition == ui::mojom::WindowOpenDisposition::kCurrentTab) {
    params->disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  }

  switch (params->disposition) {
    case ui::mojom::WindowOpenDisposition::kNewBackgroundTab:
      // Disposition trumps add types. ADD_ACTIVE is a default, so we need to
      // remove it if disposition implies the tab is going to open in the
      // background.
      params->tabstrip_add_types &= ~AddTabTypes::ADD_ACTIVE;
      break;

    case ui::mojom::WindowOpenDisposition::kNewWindow:
    case ui::mojom::WindowOpenDisposition::kNewPopup: {
      // Code that wants to open a new window typically expects it to be shown
      // automatically.
      if (params->window_action == NavigateParams::WindowAction::kNoAction) {
        params->window_action = NavigateParams::WindowAction::kShowWindow;
      }
      [[fallthrough]];
    }
    case ui::mojom::WindowOpenDisposition::kNewForegroundTab:
    case ui::mojom::WindowOpenDisposition::kSingletonTab:
      params->tabstrip_add_types |= AddTabTypes::ADD_ACTIVE;
      break;

    case ui::mojom::WindowOpenDisposition::kNewSplitView:
      // AddToNewSplit() pairs the new tab with the active tab, so the new
      // tab must not be active at insertion time.
      params->tabstrip_add_types &= ~AddTabTypes::ADD_ACTIVE;
      break;

    default:
      break;
  }
}

// Obtain the profile used by the code that originated the Navigate() request.
Profile* GetSourceProfile(NavigateParams* params) {
  // |source_site_instance| needs to be checked before |source_contents|. This
  // might matter when chrome.windows.create is used to open multiple URLs,
  // which would reuse |params| and modify |params->source_contents| across
  // navigations.
  if (params->source_site_instance) {
    return Profile::FromBrowserContext(
        params->source_site_instance->GetBrowserContext());
  }

  if (params->source_contents) {
    return Profile::FromBrowserContext(
        params->source_contents->GetBrowserContext());
  }

  return params->initiating_profile;
}

std::unique_ptr<content::WebContents> CreateTargetContents(
    const NavigateParams& params,
    const GURL& url,
    const shuttle::SessionManager::NavigationOwner& owner) {
  // Always create the new WebContents in a new SiteInstance (and therefore a
  // new BrowsingInstance), *unless* there's a |params.opener|.
  //
  // Note that the SiteInstance below is only for the "initial" placement of the
  // new WebContents (i.e. if subsequent navigation [including the initial
  // navigation] triggers a cross-process transfer, then the opener and new
  // contents can end up in separate processes).  This is fine, because even if
  // subsequent navigation is cross-process (i.e. cross-SiteInstance), then it
  // will stay in the same BrowsingInstance (creating frame proxies as needed)
  // preserving the requested opener relationship along the way.
  scoped_refptr<content::SiteInstance> initial_site_instance_for_new_contents =
      params.opener ? params.opener->GetSiteInstance()
                    : tab_util::GetSiteInstanceForNewTab(
                          params.browser->GetProfile(), url);
  // Shuttle: a tab opened from a tab in a non-default storage partition
  // stays in that partition.
  if (!params.opener && params.source_site_instance) {
    const content::StoragePartitionConfig& source_config =
        params.browser->GetProfile()
            ->GetStoragePartition(params.source_site_instance.get())
            ->GetConfig();
    if (!source_config.is_default()) {
      initial_site_instance_for_new_contents =
          content::SiteInstance::CreateForFixedStoragePartition(
              params.browser->GetProfile(), url, source_config);
    }
  }

  auto* agents = shuttle::ShuttleService::Get(params.browser->GetProfile());
  if (!owner.agent.empty() && !agents) {
    return nullptr;
  }
  if (!owner.agent.empty() && !params.opener) {
    initial_site_instance_for_new_contents =
        content::SiteInstance::CreateForFixedStoragePartition(
            params.browser->GetProfile(), url,
            agents->profiles().PartitionConfig(owner.agent));
  }

  WebContents::CreateParams create_params(
      params.browser->GetProfile(), initial_site_instance_for_new_contents);
  create_params.main_frame_name = params.frame_name;
  if (params.opener) {
    create_params.opener_id = params.opener->GetGlobalId();
  }

  create_params.opened_by_another_window = params.opened_by_another_window;

  if (params.disposition ==
      ui::mojom::WindowOpenDisposition::kNewBackgroundTab) {
    create_params.initially_hidden = true;
  }

#if defined(USE_AURA)
  if (params.browser->GetWindow() &&
      params.browser->GetWindow()->GetNativeWindow()) {
    create_params.context = params.browser->GetWindow()->GetNativeWindow();
  }
#endif

  auto contents = WebContents::Create(create_params);
  if (agents && !agents->sessions().LeaseNavigationTab(contents.get(), owner)) {
    return nullptr;
  }
  return contents;
}

}  // namespace

namespace internal {

// This class makes sure the Browser object held in |params| is made visible
// by the time it goes out of scope, provided |params| wants it to be shown.
class ScopedBrowserShower {
 public:
  explicit ScopedBrowserShower(NavigateParams& params,
                               AdditionalParams& additional_params,
                               content::WebContents** contents)
      : params_(params),
        additional_params_(additional_params),
        contents_(contents),
        modal_anchor_(additional_params.tab_modal_popup
                          ? params.source_contents.get()
                          : nullptr) {}

  ScopedBrowserShower(const ScopedBrowserShower&) = delete;
  ScopedBrowserShower& operator=(const ScopedBrowserShower&) = delete;

  ~ScopedBrowserShower() {
    ui::BaseWindow* window = params_->browser->GetWindow();
    if (params_->window_action ==
        NavigateParams::WindowAction::kShowWindowInactive) {
      // TODO(crbug.com/40284685): investigate if SHOW_WINDOW_INACTIVE needs to
      // be supported for tab modal popups.
      CHECK(!additional_params_->tab_modal_popup);
      window->ShowInactive();
    } else if (params_->window_action ==
               NavigateParams::WindowAction::kShowWindow) {
      if (additional_params_->tab_modal_popup) {
        CHECK_EQ(params_->disposition,
                 ui::mojom::WindowOpenDisposition::kNewPopup);
        CHECK_NE(modal_anchor_, nullptr);
        params_->browser->SetIsTabModalPopup(
            true, base::PassKey<ScopedBrowserShower>());
        constrained_window::ShowModalDialog(window->GetNativeWindow(),
                                            modal_anchor_);
      } else {
        window->Show();
      }
      // If a user gesture opened a popup window, focus the contents.
      if (params_->user_gesture &&
          (params_->disposition ==
               ui::mojom::WindowOpenDisposition::kNewPopup ||
           params_->disposition ==
               ui::mojom::WindowOpenDisposition::kNewPictureInPicture) &&
          *contents_) {
        (*contents_)->Focus();
        window->Activate();
      }
    }
  }

 private:
  const raw_ref<NavigateParams> params_;
  const raw_ref<AdditionalParams> additional_params_;
  const raw_ptr<content::WebContents*> contents_;
  const raw_ptr<content::WebContents> modal_anchor_;
};

base::WeakPtr<content::NavigationHandle> NavigateImpl(
    NavigateParams* params,
    AdditionalParams& additional_params) {
  TRACE_EVENT1("navigation", "chrome::Navigate", "disposition",
               params->disposition);
  CHECK(params);
  BrowserWindowInterface* source_browser = params->browser;
  if (source_browser) {
    params->initiating_profile = source_browser->GetProfile();
  }
  DCHECK(params->initiating_profile);

  if (params->initiating_profile->ShutdownStarted()) {
    // Don't navigate when the profile is shutting down.
    return nullptr;
  }

  if (params->browser && params->browser->IsDeleteScheduled()) {
    return nullptr;
  }

#if BUILDFLAG(IS_CHROMEOS)
  // Block navigation requests when in locked fullscreen mode. We allow
  // navigation requests in the webapp when locked for OnTask (only relevant for
  // non-web browser scenarios).
  // TODO(b/365146870): Remove once we consolidate locked fullscreen with
  // OnTask.
  if (source_browser) {
    if (features::IsUseUnifiedLockedStateControllerEnabled()) {
      if (!chromeos::LockedStateController::From(source_browser)
               ->GetCapabilities()
               .allow_browser_navigation) {
        return nullptr;
      }
    } else {
      if (platform_util::IsBrowserLockedFullscreen(source_browser) &&
          !ash::boca::OnTaskLockedController::From(source_browser)
               ->is_locked_for_on_task()) {
        return nullptr;
      }
    }
  }
#endif  // BUILDFLAG(IS_CHROMEOS)

  // Open System Apps in their standalone window if necessary.
  // TODO(crbug.com/40136163): Remove this code after we integrate with intent
  // handling.
#if BUILDFLAG(IS_CHROMEOS)
  const std::optional<ash::SystemWebAppType> capturing_system_app_type =
      ash::GetCapturingSystemAppForURL(params->initiating_profile, params->url);
  if (capturing_system_app_type &&
      web_app::GetSystemWebAppType(params->browser) !=
          capturing_system_app_type.value()) {
    ash::SystemAppLaunchParams swa_params;
    swa_params.url = params->url;
    ash::LaunchSystemWebAppAsync(params->initiating_profile,
                                 capturing_system_app_type.value(), swa_params);

    // It's okay to early return here, because LaunchSystemWebAppAsync uses a
    // different logic to choose (and create if necessary) a browser window for
    // system apps.
    //
    // It's okay to skip the checks and cleanups below. The link captured system
    // app will either open in its own browser window, or navigate an existing
    // browser window exclusively used by this app. For the initiating browser,
    // the navigation should appear to be cancelled.
    return nullptr;
  }
#endif

  if (!AdjustNavigateParamsForURL(params)) {
    return nullptr;
  }

  // Picture-in-picture windows are not supported in Shuttle.
  if (params->disposition ==
      ui::mojom::WindowOpenDisposition::kNewPictureInPicture) {
    return nullptr;
  }

  // Keep actual provenance separate from Chromium's ambient UI source.
  base::WeakPtr<content::WebContents> ownership_source =
      params->source_contents ? params->source_contents->GetWeakPtr() : nullptr;

  // If no source WebContents was specified, we use the selected one from the
  // target browser. This must happen before GetBrowserAndTabForDisposition()
  // has a chance to replace |params->browser| with another one, but after the
  // above check that relies on the original source_contents value.
  if (!params->source_contents && params->browser) {
    params->source_contents =
        params->browser->GetTabStripModel()->GetActiveWebContents();
  }

  // Shuttle: the window's home tab (chrome/browser/shuttle/home_tab.h) is the
  // only chrome://agents tab: opening chrome://agents switches to it (the
  // marked tab, not any tab with that URL), and a navigation away from it
  // opens a new tab instead. Agent tabs keep Chrome's behavior: they must not
  // switch the user's active tab.
  if (!params->contents_to_insert && !params->switch_to_singleton_tab &&
      !(params->source_contents &&
        shuttle::IsAgentWebContents(params->source_contents)) &&
      params->disposition != ui::mojom::WindowOpenDisposition::kNewWindow &&
      params->disposition != ui::mojom::WindowOpenDisposition::kNewPopup &&
      params->disposition != ui::mojom::WindowOpenDisposition::kOffTheRecord) {
    BrowserWindowInterface* home_browser = params->browser;
    if (!home_browser && shuttle::IsAgentsURL(params->url)) {
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
          [&](BrowserWindowInterface* browser) {
            if (browser->GetProfile() == params->initiating_profile &&
                browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
                browser->GetTabStripModel()->GetShuttleHomeTabIndex() !=
                    TabStripModel::kNoTab) {
              home_browser = browser;
              return false;
            }
            return true;
          });
    }
    if (home_browser &&
        home_browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        home_browser->GetTabStripModel()->GetShuttleHomeTabIndex() !=
            TabStripModel::kNoTab) {
      if (shuttle::IsAgentsURL(params->url)) {
        TabStripModel* const strip = home_browser->GetTabStripModel();
        const int home = strip->GetShuttleHomeTabIndex();
        WebContents* const home_contents = strip->GetWebContentsAt(home);
        base::WeakPtr<content::NavigationHandle> handle;
        if (home_contents->GetLastCommittedURL() != params->url) {
          handle = home_contents->GetController().LoadURLWithParams(
              LoadURLParamsFromNavigateParams(home_contents, params));
        }
        strip->ActivateTabAt(home);
        if (params->window_action ==
            NavigateParams::WindowAction::kShowWindow) {
          home_browser->GetWindow()->Activate();
        }
        params->browser = home_browser;
        params->navigated_or_inserted_contents = home_contents;
        return handle;
      } else if ((params->disposition ==
                      ui::mojom::WindowOpenDisposition::kCurrentTab ||
                  params->disposition ==
                      ui::mojom::WindowOpenDisposition::kNewSplitView) &&
                 shuttle::IsHomeTab(params->source_contents)) {
        params->disposition =
            ui::mojom::WindowOpenDisposition::kNewForegroundTab;
      }
    }
  }

  WebContents* contents_to_navigate_or_insert =
      params->contents_to_insert.get();
  if (params->switch_to_singleton_tab) {
    DCHECK_EQ(params->disposition,
              ui::mojom::WindowOpenDisposition::kSingletonTab);
    contents_to_navigate_or_insert = params->switch_to_singleton_tab;
  }

  int singleton_index = -1;

  std::tuple<BrowserWindowInterface*, int> browser_and_index =
      GetBrowserAndTabForDisposition(*params, additional_params);
  params->browser = std::get<0>(browser_and_index);
  singleton_index = std::get<1>(browser_and_index);

  if (!params->browser) {
    return nullptr;
  }

  // Trying to open a background tab when in a non-tabbed app browser results in
  // focusing a regular browser window and opening a tab in the background
  // of that window. Change the disposition to NEW_FOREGROUND_TAB so that
  // the new tab is focused.
  if (source_browser &&
      source_browser->GetType() == BrowserWindowInterface::Type::TYPE_APP &&
      params->disposition ==
          ui::mojom::WindowOpenDisposition::kNewBackgroundTab) {
    params->disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  }

  if (singleton_index != -1) {
    contents_to_navigate_or_insert =
        params->browser->GetTabStripModel()->GetWebContentsAt(singleton_index);
  } else if (params->disposition ==
             ui::mojom::WindowOpenDisposition::kSwitchToTab) {
    // The user is trying to open a tab that no longer exists. If we open a new
    // tab, it could leave orphaned NTPs around, but always overwriting the
    // current tab could could clobber state that the user was trying to
    // preserve. Fallback to the behavior used for singletons: overwrite the
    // current tab if it's the NTP, otherwise open a new tab.
    params->disposition = ui::mojom::WindowOpenDisposition::kSingletonTab;
    ShowSingletonTabOverwritingNTP(params);
    return nullptr;
  }
#if BUILDFLAG(IS_CHROMEOS)
  if (source_browser && source_browser != params->browser) {
    // When the newly created browser was spawned by a browser which visits
    // another user's desktop, it should be shown on the same desktop as the
    // originating one. (This is part of the desktop separation per profile).
    auto* window_manager = ash::Shell::Get()->multi_user_window_manager();
    // Some unit tests have no client instantiated.
    if (window_manager) {
      aura::Window* src_window = source_browser->GetWindow()->GetNativeWindow();
      aura::Window* new_window =
          params->browser->GetWindow()->GetNativeWindow();
      const AccountId& src_account_id =
          window_manager->GetUserPresentingWindow(src_window);
      if (src_account_id !=
          window_manager->GetUserPresentingWindow(new_window)) {
        // Once the window gets presented, it should be shown on the same
        // desktop as the desktop of the creating browser. Note that this
        // command will not show the window if it wasn't shown yet by the
        // browser creation.
        window_manager->ShowWindowForUser(new_window, src_account_id);
      }
    }
  }
#endif

  // Navigate() must not return early after this point.

  if (GetSourceProfile(params) != params->browser->GetProfile()) {
    // A tab is being opened from a link from a different profile, we must reset
    // source information that may cause state to be shared.
    params->opener = nullptr;
    params->source_contents = nullptr;
    ownership_source.reset();
    params->source_site_instance = nullptr;
    params->referrer = content::Referrer();
  }

  // Make sure the Browser is shown if params call for it.
  ScopedBrowserShower shower(*params, additional_params,
                             &contents_to_navigate_or_insert);

  // Some dispositions need coercion to base types.
  NormalizeDisposition(params);

  // If a new window has been created, it needs to be shown.
  if (params->window_action == NavigateParams::WindowAction::kNoAction &&
      source_browser != params->browser &&
      params->browser->GetTabStripModel()->empty()) {
    params->window_action = NavigateParams::WindowAction::kShowWindow;
  }

  // If we create a popup window from a non user-gesture, don't activate it.
  if (params->window_action == NavigateParams::WindowAction::kShowWindow &&
      params->disposition == ui::mojom::WindowOpenDisposition::kNewPopup &&
      params->user_gesture == false) {
    params->window_action = NavigateParams::WindowAction::kShowWindowInactive;
  }

  // Determine if the navigation was user initiated. If it was, we need to
  // inform the target WebContents, and we may need to update the UI.
  bool user_initiated =
      params->transition & ui::PAGE_TRANSITION_FROM_ADDRESS_BAR ||
      !ui::PageTransitionIsWebTriggerable(params->transition);

  base::WeakPtr<content::NavigationHandle> navigation_handle;

  std::unique_ptr<tabs::TabModel> tab_to_insert;
  std::optional<TabStripModel::TabInsertion> tab_insertion;
  if (params->contents_to_insert) {
    // Native contents already have their partition and possibly an opener
    // lease. Resolve placement without adopting the active tab's identity.
    auto* strip = params->browser->GetTabStripModel();
    strip->PrepareToAddTab();
    auto* agents = shuttle::ShuttleService::Get(params->browser->GetProfile());
    const std::string agent = shuttle::ProfileRegistry::IdForConfig(
        params->contents_to_insert->GetPrimaryMainFrame()
            ->GetStoragePartition()
            ->GetConfig());
    std::optional<tab_groups::TabGroupId> group;
    if (agents && !agent.empty()) {
      group = agents->sessions().GroupOfAgentIn(agent, strip);
    } else if (ownership_source) {
      group = strip->GetTabGroupForTab(
          strip->GetIndexOfWebContents(ownership_source.get()));
      if (group && agents && !agents->AgentOfGroup(*group).empty()) {
        group.reset();
      }
    } else if (params->group &&
               (!agents || agents->AgentOfGroup(*params->group).empty())) {
      group = params->group;
    }
    if (source_browser != params->browser) {
      params->tabstrip_index = strip->count();
    }
    if (params->tabstrip_index != -1) {
      params->tabstrip_add_types |= AddTabTypes::ADD_FORCE_INDEX;
    }
    tab_insertion = strip->GetTabInsertion(
        params->tabstrip_index, params->transition, params->tabstrip_add_types,
        group, /*inherit_group=*/false);
    tab_to_insert =
        std::make_unique<tabs::TabModel>(std::move(params->contents_to_insert),
                                         params->browser->GetTabStripModel());
    if (params->source_contents &&
        ((params->tabstrip_add_types & AddTabTypes::ADD_INHERIT_OPENER) ||
         params->user_gesture)) {
      tab_to_insert->set_opener(
          tabs::TabInterface::MaybeGetFromContents(params->source_contents));
    }
  }

  // If no target WebContents was specified (and we didn't seek and find a
  // singleton), we need to construct one if we are supposed to target a new
  // tab.
  if (!contents_to_navigate_or_insert) {
    DCHECK(!params->url.is_empty());
    if (params->disposition ==
            ui::mojom::WindowOpenDisposition::kNewSplitView &&
        params->source_contents) {
      tabs::TabInterface* const source_tab =
          tabs::TabInterface::MaybeGetFromContents(params->source_contents);
      if (source_tab && source_tab->IsSplit()) {
        const split_tabs::SplitTabId split_id = source_tab->GetSplit().value();
        if (params->browser->GetTabStripModel()->ContainsSplit(split_id)) {
          split_tabs::SplitTabData* const split_data =
              params->browser->GetTabStripModel()->GetSplitData(split_id);
          for (tabs::TabInterface* tab : split_data->ListTabs()) {
            if (tab != source_tab) {
              contents_to_navigate_or_insert = tab->GetContents();
              break;
            }
          }
        }
      }
    }

    if (!contents_to_navigate_or_insert) {
      if (params->disposition !=
          ui::mojom::WindowOpenDisposition::kCurrentTab) {
        auto* strip = params->browser->GetTabStripModel();
        strip->PrepareToAddTab();
        if (source_browser != params->browser) {
          params->tabstrip_index = strip->count();
        }
        if (params->tabstrip_index != -1) {
          params->tabstrip_add_types |= AddTabTypes::ADD_FORCE_INDEX;
        }
        content::WebContents* source =
            params->opener
                ? content::WebContents::FromRenderFrameHost(params->opener)
                : ownership_source.get();
        auto* agents =
            shuttle::ShuttleService::Get(params->browser->GetProfile());
        std::optional<content::StoragePartitionConfig> inherited_partition;
        if (params->source_site_instance) {
          inherited_partition =
              params->browser->GetProfile()
                  ->GetStoragePartition(params->source_site_instance.get())
                  ->GetConfig();
        }
        std::optional<tab_groups::TabGroupId> group = params->group;
        if (source) {
          group =
              strip->GetTabGroupForTab(strip->GetIndexOfWebContents(source));
        } else if (inherited_partition) {
          const std::string inherited_agent =
              shuttle::ProfileRegistry::IdForConfig(*inherited_partition);
          group =
              agents && !inherited_agent.empty()
                  ? agents->sessions().GroupOfAgentIn(inherited_agent, strip)
                  : std::nullopt;
        } else if (!group &&
                   !(params->tabstrip_add_types & AddTabTypes::ADD_PINNED)) {
          group = strip->GetFocusedGroup();
        }
        tab_insertion = strip->GetTabInsertion(
            params->tabstrip_index, params->transition,
            params->tabstrip_add_types, group,
            (!source && !inherited_partition) || group.has_value());
        shuttle::SessionManager::NavigationOwner owner;
        if (agents) {
          auto resolved_owner = agents->sessions().ResolveNavigationOwner(
              source, inherited_partition, tab_insertion->group);
          if (!resolved_owner.has_value()) {
            return {};
          }
          owner = std::move(*resolved_owner);
        }
        auto contents = CreateTargetContents(*params, params->url, owner);
        if (!contents) {
          return {};
        }
        tab_to_insert =
            std::make_unique<tabs::TabModel>(std::move(contents), strip);
        if (params->source_contents &&
            ((params->tabstrip_add_types & AddTabTypes::ADD_INHERIT_OPENER) ||
             params->user_gesture)) {
          tab_to_insert->set_opener(tabs::TabInterface::MaybeGetFromContents(
              params->source_contents));
        }
        contents_to_navigate_or_insert = tab_to_insert->GetContents();
#if BUILDFLAG(ENABLE_CAPTIVE_PORTAL_DETECTION)
        captive_portal::CaptivePortalTabHelper::FromWebContents(
            contents_to_navigate_or_insert)
            ->set_window_type(params->captive_portal_window_type);
#endif
      } else {
        // ... otherwise if we're loading in the current tab, the target is the
        // same as the source.
        DCHECK(params->source_contents);
        contents_to_navigate_or_insert = params->source_contents;
      }
    }

    // Try to handle non-navigational URLs that popup dialogs and such, these
    // should not actually navigate.
    if (!HandleNonNavigationAboutURL(
            params->url, contents_to_navigate_or_insert->GetBrowserContext())) {
      // Perform the actual navigation, tracking whether it came from the
      // renderer.
      NavigationController::LoadURLParams load_url_params =
          LoadURLParamsFromNavigateParams(contents_to_navigate_or_insert,
                                          params);
      navigation_handle =
          contents_to_navigate_or_insert->GetController().LoadURLWithParams(
              load_url_params);
    }
  } else {
    // |contents_to_navigate_or_insert| was specified non-NULL, and so we assume
    // it has already been navigated appropriately. We need to do nothing more
    // other than add it to the appropriate tabstrip.
  }

  // If the user navigated from the omnibox, and the selected tab is going to
  // lose focus, then make sure the focus for the source tab goes away from the
  // omnibox.
  if (params->source_contents &&
      (params->disposition ==
           ui::mojom::WindowOpenDisposition::kNewForegroundTab ||
       params->disposition == ui::mojom::WindowOpenDisposition::kNewWindow) &&
      (params->tabstrip_add_types & AddTabTypes::ADD_INHERIT_OPENER)) {
    params->source_contents->Focus();
  }

  if (params->source_contents == contents_to_navigate_or_insert) {
    // The navigation occurred in the source tab.
    BrowserUiController::From(params->browser)
        ->UpdateUIForNavigationInTab(contents_to_navigate_or_insert,
                                     params->transition, params->window_action,
                                     user_initiated);
  } else if (singleton_index == -1) {
    if (tab_to_insert) {
      if (source_browser != params->browser) {
        params->tabstrip_index = params->browser->GetTabStripModel()->count();
      }

      // If some non-default value is set for the index, we should tell the
      // TabStripModel to respect it.
      if (params->tabstrip_index != -1) {
        params->tabstrip_add_types |= AddTabTypes::ADD_FORCE_INDEX;
      }

      // Maybe notify that an open operation has been done from a gesture.
      // TODO(crbug.com/40719979): preferably pipe this information through the
      // TabStripModel instead. See bug for deeper discussion.
      if (params->user_gesture && source_browser == params->browser) {
        BrowserWindow::FromBrowser(params->browser)
            ->LinkOpeningFromGesture(params->disposition);
      }

      std::optional<tab_groups::TabGroupId> group = params->group;
      if (!(params->tabstrip_add_types & AddTabTypes::ADD_PINNED)) {
        if (!group.has_value()) {
          group = params->browser->GetTabStripModel()->GetFocusedGroup();
        }
      }
      // The navigation should insert a new tab into the target Browser.
      if (tab_insertion) {
        params->browser->GetTabStripModel()->AddTab(
            std::move(tab_to_insert), params->transition, *tab_insertion);
      } else {
        params->browser->GetTabStripModel()->AddTab(
            std::move(tab_to_insert), params->tabstrip_index,
            params->transition, params->tabstrip_add_types, group);
      }

      if (tab_insertion) {
        if (auto* agents =
                shuttle::ShuttleService::Get(params->browser->GetProfile())) {
          agents->sessions().FinishNavigationTab(
              contents_to_navigate_or_insert);
        }
      }

      // For NEW_SPLIT_VIEW, pair the new tab with the active tab. The
      // "already split" case is handled above by navigating the partner pane.
      if (params->disposition ==
              ui::mojom::WindowOpenDisposition::kNewSplitView &&
          contents_to_navigate_or_insert) {
        TabStripModel* const tab_strip_model =
            params->browser->GetTabStripModel();
        tabs::TabInterface* const new_tab =
            tabs::TabInterface::MaybeGetFromContents(
                contents_to_navigate_or_insert);
        const int new_tab_index = tab_strip_model->GetIndexOfTab(new_tab);
        tabs::TabInterface* const active_tab = tab_strip_model->GetActiveTab();
        tabs::TabInterface* const source_tab =
            params->source_contents ? tabs::TabInterface::MaybeGetFromContents(
                                          params->source_contents)
                                    : active_tab;
        if (new_tab_index != TabStripModel::kNoTab && active_tab &&
            active_tab != new_tab && !active_tab->IsSplit() &&
            (!source_tab || !source_tab->IsSplit())) {
          // For window.open() split tab requests, apply the position and size
          // hints. Otherwise, use the default visual data.
          split_tabs::SplitTabVisualData visual_data;
          bool new_tab_first = false;
          if (params->window_features.is_split) {
            CHECK(base::FeatureList::IsEnabled(
                blink::features::kWindowOpenSplitTab));
            visual_data = GetWindowOpenSplitTabVisualData(
                params->window_features, new_tab_first);
          }
          const split_tabs::SplitTabId split_id =
              tab_strip_model->AddToNewSplit(
                  {new_tab_index}, visual_data,
                  split_tabs::SplitTabCreatedSource::kLinkClick);
          // AddToNewSplit() orders the split by tab strip index, which normally
          // puts the new tab second. For window.open() split tab requests,
          // reverse the split if the new tab should be first. The ratio in
          // `visual_data` already accounts for this order.
          if (params->window_features.is_split &&
              new_tab_first !=
                  (tab_strip_model->GetSplitData(split_id)->ListTabs()[0] ==
                   new_tab)) {
            tab_strip_model->ReverseTabsInSplit(split_id);
          }
        }
        if (new_tab) {
          // AddToNewSplit() makes the split contiguous and gives the new tab
          // the active tab's pinned state and group, moving the new tab next to
          // the active tab if it is not already there. In particular, when the
          // active tab is pinned, the new (unpinned) tab was inserted after the
          // pinned tabs, so after the move `new_tab_index` refers to whichever
          // tab was shifted into its old slot, e.g. the pinned tab to the right
          // of the split. Activate by tab rather than by index so that tab can
          // never be focused instead of the new split tab.
          tab_strip_model->ActivateTab(new_tab);
        }
      }
    }
  }

  if (singleton_index >= 0) {
    // If switching browsers, make sure it is shown.
    if (params->disposition == ui::mojom::WindowOpenDisposition::kSwitchToTab &&
        params->browser != source_browser) {
      params->window_action = NavigateParams::WindowAction::kShowWindow;
    }

    if (contents_to_navigate_or_insert->IsCrashed()) {
      contents_to_navigate_or_insert->GetController().Reload(
          content::ReloadType::NORMAL, true);
    } else if (params->path_behavior == NavigateParams::IGNORE_AND_NAVIGATE &&
               contents_to_navigate_or_insert->GetURL() != params->url) {
      NavigationController::LoadURLParams load_url_params =
          LoadURLParamsFromNavigateParams(contents_to_navigate_or_insert,
                                          params);
      navigation_handle =
          contents_to_navigate_or_insert->GetController().LoadURLWithParams(
              load_url_params);
    }

    // If the singleton tab isn't already selected, select it.
    if (params->source_contents != contents_to_navigate_or_insert) {
      // Use the index before the potential close below, because it could
      // make the index refer to a different tab.
      auto gesture_type = user_initiated
                              ? TabStripUserGestureDetails::GestureType::kOther
                              : TabStripUserGestureDetails::GestureType::kNone;
      bool should_close_this_tab = false;
      if (params->disposition ==
          ui::mojom::WindowOpenDisposition::kSwitchToTab) {
        // Close orphaned NTP (and the like) with no history when the user
        // switches away from them.
        if (params->source_contents) {
          if (params->source_contents->GetController().CanGoBack() ||
              (params->source_contents->GetLastCommittedURL().spec() !=
                   chrome::ChromeUINewTabURLAsGURL() &&
               params->source_contents->GetLastCommittedURL().spec() !=
                   url::kAboutBlankURL)) {
            // Blur location bar before state save in ActivateTabAt() below.
            params->source_contents->Focus();
          } else {
            should_close_this_tab = true;
          }
        }
      }
      params->browser->GetTabStripModel()->ActivateTabAt(
          singleton_index, TabStripUserGestureDetails(gesture_type));
      // Close tab after switch so index remains correct.
      if (should_close_this_tab) {
        params->source_contents->Close();
      }
    }
  }

  params->navigated_or_inserted_contents = contents_to_navigate_or_insert;

  return navigation_handle;
}

base::WeakPtr<content::NavigationHandle> ShowTabModalPopup(
    NavigateParams& params) {
  AdditionalParams additional_params;
  additional_params.tab_modal_popup = true;
  return NavigateImpl(&params, additional_params);
}

}  // namespace internal

base::WeakPtr<content::NavigationHandle> Navigate(NavigateParams* params) {
  AdditionalParams additional_params;
  return internal::NavigateImpl(params, additional_params);
}

void Navigate(NavigateParams* params,
              base::OnceCallback<void(base::WeakPtr<content::NavigationHandle>)>
                  callback) {
  CHECK(params);
  base::WeakPtr<content::NavigationHandle> handle = Navigate(params);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(std::move(callback), handle));
}
