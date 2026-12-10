// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/webui/cr_components/searchbox/searchbox_omnibox_client.h"

#include <optional>
#include <utility>

#include "base/containers/circular_deque.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/autocomplete/autocomplete_classifier_factory.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/omnibox/autocomplete_controller_emitter_factory.h"
#include "chrome/browser/predictors/autocomplete_action_predictor.h"
#include "chrome/browser/predictors/autocomplete_action_predictor_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/ui/omnibox/omnibox_controller.h"
#include "components/omnibox/browser/autocomplete_classifier.h"
#include "components/page_load_metrics/browser/navigation_initiator.h"
#include "components/prefs/pref_service.h"
#include "components/safe_browsing/buildflags.h"
#include "components/search_engines/template_url_service.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "extensions/buildflags/buildflags.h"
#include "ui/base/mojom/window_open_disposition.mojom-shared.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

#if BUILDFLAG(ENABLE_EXTENSIONS) && BUILDFLAG(SAFE_BROWSING_AVAILABLE)
#endif

namespace {

// Owns queued `OpenUrlAsync()` requests for a `WebContents` so their `params`
// and `navigation_handle_callback`s are destroyed with the `WebContents` rather
// than outliving it (and its `BrowserContext`/`Profile`) in the task queue.
class PendingNavigations
    : public content::WebContentsUserData<PendingNavigations> {
 public:
  explicit PendingNavigations(content::WebContents* web_contents)
      : content::WebContentsUserData<PendingNavigations>(*web_contents) {}
  ~PendingNavigations() override = default;

  void Enqueue(const content::OpenURLParams& params,
               base::OnceCallback<void(content::NavigationHandle&)>
                   navigation_handle_callback) {
    pending_.push_back({params, std::move(navigation_handle_callback)});
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PendingNavigations::RunNext,
                                  weak_ptr_factory_.GetWeakPtr()));
  }

  WEB_CONTENTS_USER_DATA_KEY_DECL();

 private:
  struct Request {
    content::OpenURLParams params;
    base::OnceCallback<void(content::NavigationHandle&)> callback;
  };

  void RunNext() {
    if (pending_.empty()) {
      return;
    }
    content::WebContents& web_contents = GetWebContents();
    if (web_contents.IsBeingDestroyed()) {
      web_contents.RemoveUserData(UserDataKey());
      return;
    }
    Request request = std::move(pending_.front());
    pending_.pop_front();
    if (pending_.empty()) {
      web_contents.RemoveUserData(UserDataKey());
    }
    // `this` may have been destroyed above, and `OpenURL()` may synchronously
    // destroy `web_contents` (and any remaining `this`), so do not access
    // `this` past this point.
    web_contents.OpenURL(request.params, std::move(request.callback));
  }

  base::circular_deque<Request> pending_;
  base::WeakPtrFactory<PendingNavigations> weak_ptr_factory_{this};
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(PendingNavigations);

// Shuttle: inlined from searchbox_utils (removed by the fork). A WebUI
// searchbox must navigate the tab that hosts it this way: the navigation can
// destroy the hosting WebUI (and `this`) before `WebContents::OpenURL()`
// returns, so it runs in a new task.
void OpenUrlAsync(content::WebContents* web_contents,
                  const content::OpenURLParams& params,
                  base::OnceCallback<void(content::NavigationHandle&)>
                      navigation_handle_callback) {
  if (!web_contents || web_contents->IsBeingDestroyed()) {
    return;
  }
  PendingNavigations::GetOrCreateForWebContents(web_contents)
      ->Enqueue(params, std::move(navigation_handle_callback));
}

}  // namespace

SearchboxOmniboxClient::SearchboxOmniboxClient(
    Profile* profile,
    content::WebContents* web_contents)
    : profile_(profile),
      web_contents_(web_contents),
      scheme_classifier_(ChromeAutocompleteSchemeClassifier(profile)) {}

SearchboxOmniboxClient::~SearchboxOmniboxClient() = default;

std::unique_ptr<AutocompleteProviderClient>
SearchboxOmniboxClient::CreateAutocompleteProviderClient() {
  return std::make_unique<ChromeAutocompleteProviderClient>(profile_);
}

bool SearchboxOmniboxClient::IsPasteAndGoEnabled() const {
  return false;
}

SessionID SearchboxOmniboxClient::GetSessionID() const {
  return sessions::SessionTabHelper::IdForTab(web_contents_);
}

PrefService* SearchboxOmniboxClient::GetPrefs() {
  return profile_->GetPrefs();
}

const PrefService* SearchboxOmniboxClient::GetPrefs() const {
  return profile_->GetPrefs();
}

AutocompleteControllerEmitter*
SearchboxOmniboxClient::GetAutocompleteControllerEmitter() {
  return AutocompleteControllerEmitterFactory::GetForBrowserContext(profile_);
}

TemplateURLService* SearchboxOmniboxClient::GetTemplateURLService() {
  return TemplateURLServiceFactory::GetForProfile(profile_);
}

const AutocompleteSchemeClassifier&
SearchboxOmniboxClient::GetSchemeClassifier() const {
  return scheme_classifier_;
}

AutocompleteClassifier* SearchboxOmniboxClient::GetAutocompleteClassifier() {
  return AutocompleteClassifierFactory::GetForProfile(profile_);
}

bool SearchboxOmniboxClient::ShouldDefaultTypedNavigationsToHttps() const {
  return false;
}

int SearchboxOmniboxClient::GetHttpsPortForTesting() const {
  return 0;
}

bool SearchboxOmniboxClient::IsUsingFakeHttpsForHttpsUpgradeTesting() const {
  return false;
}

gfx::Image SearchboxOmniboxClient::GetSizedIcon(
    const gfx::VectorIcon& vector_icon_type,
    SkColor vector_icon_color) const {
  return gfx::Image();
}

std::u16string SearchboxOmniboxClient::GetFormattedFullURL() const {
  return u"";
}

std::u16string SearchboxOmniboxClient::GetURLForDisplay() const {
  return u"";
}

GURL SearchboxOmniboxClient::GetNavigationEntryURL() const {
  return GURL();
}

security_state::SecurityLevel SearchboxOmniboxClient::GetSecurityLevel() const {
  return security_state::SecurityLevel::NONE;
}

net::CertStatus SearchboxOmniboxClient::GetCertStatus() const {
  return 0;
}

const gfx::VectorIcon& SearchboxOmniboxClient::GetVectorIcon() const {
  return vector_icon_;
}

gfx::Image SearchboxOmniboxClient::GetFaviconForPageUrl(
    const GURL& page_url,
    FaviconFetchedCallback on_favicon_fetched) {
  return gfx::Image();
}

void SearchboxOmniboxClient::OnURLOpenedFromOmnibox(OmniboxLog* log) {
  predictors::AutocompleteActionPredictorFactory::GetForProfile(profile_)
      ->OnOmniboxOpenedUrl(*log);
}

void SearchboxOmniboxClient::OnAutocompleteAccept(
    const GURL& destination_url,
    TemplateURLRef::PostContent* post_content,
    ui::mojom::WindowOpenDisposition disposition,
    ui::PageTransition transition,
    omnibox::AutocompleteMatchType match_type,
    base::TimeTicks match_selection_timestamp,
    bool destination_url_entered_without_scheme,
    bool destination_url_entered_with_http_scheme,
    const std::u16string& text,
    const AutocompleteMatch& match,
    const AutocompleteMatch& alternative_nav_match) {
  base::OnceCallback<void(content::NavigationHandle&)>
      navigation_handle_callback;
  if (std::optional<page_load_metrics::NavigationInitiator> initiator =
          GetNavigationInitiator()) {
    // TODO(crbug.com/589820050): Rewrite using ChromeNavigationUIData.
    navigation_handle_callback =
        page_load_metrics::NavigationInitiatorHolder::AttacherCallback(
            *initiator);
  }

  // `web_contents_` hosts the WebUI that owns `this`, so the navigation must
  // not run on this stack; see `OpenUrlAsync()`.
  OpenUrlAsync(web_contents_,
               content::OpenURLParams::CreateBrowserInitiated(
                   destination_url, disposition, transition),
               std::move(navigation_handle_callback));
}

void SearchboxOmniboxClient::OpenUrl(
    GURL gurl,
    ui::mojom::WindowOpenDisposition disposition) {
  base::OnceCallback<void(content::NavigationHandle&)>
      navigation_handle_callback;
  if (std::optional<page_load_metrics::NavigationInitiator> initiator =
          GetNavigationInitiator()) {
    // TODO(crbug.com/589820050): Rewrite using ChromeNavigationUIData.
    navigation_handle_callback =
        page_load_metrics::NavigationInitiatorHolder::AttacherCallback(
            *initiator);
  }

  // `web_contents_` hosts the WebUI that owns `this`, so the navigation must
  // not run on this stack; see `OpenUrlAsync()`.
  OpenUrlAsync(web_contents_,
               content::OpenURLParams::CreateBrowserInitiated(
                   gurl, disposition, ui::PAGE_TRANSITION_GENERATED),
               std::move(navigation_handle_callback));
}

base::WeakPtr<OmniboxClient> SearchboxOmniboxClient::AsWeakPtr() {
  return weak_factory_.GetWeakPtr();
}

std::optional<page_load_metrics::NavigationInitiator>
SearchboxOmniboxClient::GetNavigationInitiator() const {
  // TODO(crbug.com/589816516): Make this pure virtual once all subclasses
  // specify their `NavigationInitiator` (or explicitly opt out).
  return std::nullopt;
}
