// Copyright 2022 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/webui/omnibox_popup/omnibox_popup_ui.h"

#include <atomic>
#include <optional>
#include <string_view>

#include "base/json/json_writer.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/location_bar/location_bar.h"
#include "chrome/browser/ui/omnibox/chrome_omnibox_client.h"
#include "chrome/browser/ui/omnibox/omnibox_controller.h"
#include "chrome/browser/ui/omnibox/omnibox_edit_model.h"
#include "chrome/browser/ui/omnibox/omnibox_next_features.h"
#include "chrome/browser/ui/omnibox/omnibox_popup_view.h"
#include "chrome/browser/ui/omnibox/omnibox_view.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/webui/favicon_source.h"
#include "chrome/browser/ui/webui/metrics_reporter/metrics_reporter_service.h"
#include "chrome/browser/ui/webui/omnibox_popup/full_webui_omnibox_layout_helper.h"
#include "chrome/browser/ui/webui/omnibox_popup/omnibox_popup_handler.h"
#include "chrome/browser/ui/webui/omnibox_popup/omnibox_popup_web_contents_helper.h"
#include "chrome/browser/ui/webui/sanitized_image/sanitized_image_source.h"
#include "chrome/browser/ui/webui/searchbox/webui_omnibox_full_handler.h"
#include "chrome/browser/ui/webui/searchbox/webui_omnibox_handler.h"
#include "chrome/browser/ui/webui/theme_colors_source_manager.h"
#include "chrome/browser/ui/webui/theme_colors_source_manager_factory.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_webui_profile.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_webui_user_profile.h"
#include "chrome/browser/ui/webui/webui_embedding_context.h"
#include "chrome/common/webui_url_constants.h"
#include "chrome/grit/generated_resources.h"
#include "chrome/grit/omnibox_popup_resources.h"
#include "chrome/grit/omnibox_popup_resources_map.h"
#include "components/favicon_base/favicon_url_parser.h"
#include "components/omnibox/common/omnibox_features.h"
#include "components/strings/grit/components_strings.h"
#include "content/public/browser/web_ui_data_source.h"
#include "net/base/url_util.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/ui_base_features.h"
#include "ui/webui/webui_util.h"

bool OmniboxPopupUIConfig::IsWebUIEnabled(
    content::BrowserContext* browser_context) {
  return omnibox::internal::IsWebUIOmniboxFullPopupEnabled() ||
         omnibox::IsWebUIOmniboxPopupEnabled();
}

bool OmniboxPopupUIConfig::ShouldCrashOnJavascriptErrorInDevelopmentBuild()
    const {
  return true;
}

OmniboxPopupUI::OmniboxPopupUI(content::WebUI* web_ui)
    : TopChromeWebUIController(web_ui,
                               /*enable_chrome_send=*/true,
                               /*enable_chrome_histograms=*/true),
      content::WebContentsObserver(web_ui->GetWebContents()),
      profile_(webui::GetUserProfile(web_ui->GetWebContents())) {
  content::WebUIDataSource* source = content::WebUIDataSource::CreateAndAdd(
      Profile::FromWebUI(web_ui), chrome::kChromeUIOmniboxPopupHost);

  source->AddLocalizedStrings(
      SearchboxHandler::GetProfileIndependentWebUIDataSourceDict(
          {.enable_voice_search = false, .enable_lens_search = false}));
  // The values that depend on the profile. If the data source is shared by the
  // windows of all profiles, WebUIRenderFrameCreated() passes them to each
  // frame instead.
  if (!webui::IsWebUIDataSourceShared(web_ui)) {
    source->AddLocalizedStrings(GetProfileLoadTimeData(profile_));
  }

  // Default search engine placeholders, see
  // `omnibox_popup::mojom::PlaceholderType`. `$1` is the search engine name.
  source->AddLocalizedString("omniboxSearchOrTypeUrlPlaceholder",
                             IDS_OMNIBOX_PLACEHOLDER_TEXT);
  source->AddLocalizedString("omniboxAskOrTypeUrlPlaceholder",
                             IDS_WEBUI_OMNIBOX_PLACEHOLDER_TEXT);
  // The Views omnibox's accessible name and placeholder.
  source->AddLocalizedString("omniboxAccessibleName", IDS_ACCNAME_LOCATION);
  source->AddLocalizedString("omniboxAccessiblePlaceholder",
                             IDS_ACC_OMNIBOX_AUTOCOMPLETE_PLACEHOLDER);

  source->AddBoolean("isTopChromeSearchbox", true);
  FullWebUIOmniboxLayoutHelper::PopulateLoadTimeData(source);
  source->AddBoolean(
      "omniboxPopupDebugEnabled",
      base::FeatureList::IsEnabled(omnibox::kWebUIOmniboxPopupDebug));
  source->AddBoolean("omniboxDogfoodFeedbackEnabled",
                     omnibox::internal::IsWebUIOmniboxFullPopupEnabled() &&
                         omnibox::kWebUIOmniboxFullPopupDogfoodFeedback.Get());
  source->AddBoolean("webuiOmniboxPopupSelectionControlEnabled",
                     base::FeatureList::IsEnabled(
                         omnibox::kWebUIOmniboxPopupSelectionControl));
  source->AddBoolean("omniboxFullWebUIShadowEnabled",
                     omnibox::ShouldDrawFullPopupShadowInWebUI());
  source->AddBoolean("useUnbounded",
                     omnibox::ShouldHostUnboundedOmniboxInLocationBar());
  source->AddBoolean("searchboxMultiline",
                     omnibox::internal::IsWebUIOmniboxFullPopupEnabled() &&
                         omnibox::kWebUIOmniboxFullPopupMultiline.Get());

  source->AddBoolean("reportMetrics", true);
  source->AddString("charTypedToPaintMetricName",
                    "Omnibox.WebUI.CharTypedToRepaintLatency.ToPaint");
  source->AddString(
      "resultChangedToPaintMetricName",
      "Omnibox.Popup.WebUI.ResultChangedToRepaintLatency.ToPaint");

  source->AddBoolean(
      "caretAnimationEnabled",
      base::FeatureList::IsEnabled(omnibox::kOmniboxAnimatedCaret));
  source->AddBoolean(
      "energyEffectEnabled",
      base::FeatureList::IsEnabled(omnibox::kEnergyEffectInOmnibox));
  source->AddBoolean(
      "energyEffectAnimationEnabled",
      base::FeatureList::IsEnabled(omnibox::kEnergyEffectInOmnibox));

  int default_resource = IDR_OMNIBOX_POPUP_OMNIBOX_POPUP_HTML;
  if (omnibox::internal::IsWebUIOmniboxFullPopupEnabled()) {
    default_resource = IDR_OMNIBOX_POPUP_OMNIBOX_POPUP_FULL_HTML;
    // Shuttle: the WebUI toolbar (and its layout_constants_v<N>.css helper) is
    // removed.
  }
  webui::SetupWebUIDataSource(source, kOmniboxPopupResources, default_resource);
  webui::EnableTrustedTypesCSP(source);
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::MediaSrc,
      "media-src blob: data: 'self';");

  {
    // The URL data sources are added to the profile of the WebUI, which is
    // shared by the windows of all profiles in TopChromeWebUIProfile.
    Profile* webui_profile = Profile::FromWebUI(web_ui);
    content::URLDataSource::Add(
        webui_profile, std::make_unique<SanitizedImageSource>(webui_profile));
    content::URLDataSource::Add(
        webui_profile, std::make_unique<FaviconSource>(
                           webui_profile, chrome::FaviconUrlFormat::kFavicon2));
  }
}

OmniboxPopupUI::~OmniboxPopupUI() = default;

WEB_UI_CONTROLLER_TYPE_IMPL(OmniboxPopupUI)

// static
base::DictValue OmniboxPopupUI::GetProfileLoadTimeData(Profile* profile) {
  // Shuttle: no contextual search session, so drag and drop of context is
  // never allowed.
  base::DictValue dict =
      SearchboxHandler::GetProfileDependentWebUIDataSourceDict(
          profile, {.session_allows_drag_and_drop = false});

  // We lack `WebContents` `ColorProvider` context to fetch theme from.
  // Default to light mode; `OmniboxPopupHandler` will push the correct themed
  // icon upon connection.
  dict.Set("searchboxDefaultIcon",
           GetDefaultSearchProviderIcon(
               TemplateURLServiceFactory::GetForProfile(profile),
               /*is_dark_mode=*/false));
  return dict;
}

void OmniboxPopupUI::WebUIRenderFrameCreated(
    content::RenderFrameHost* render_frame_host) {
  // If the data source isn't shared, the constructor added these values to it.
  if (!webui::IsWebUIDataSourceShared(web_ui())) {
    return;
  }
  if (std::optional<std::string> json =
          base::WriteJson(GetProfileLoadTimeData(profile_))) {
    render_frame_host->SetWebUIProperty("profileLoadTimeData", *json);
  }
}

// The popup's chrome://theme/colors.css and layout_constants_v0.css are
// render-blocking stylesheets in <head>. Serve them from the renderer without
// a browser round-trip, like the WebUI toolbar's.
void OmniboxPopupUI::PopulateLocalResourceLoaderConfig(
    blink::mojom::LocalResourceLoaderConfig* config,
    const url::Origin& requesting_origin) {
  auto* theme_colors_manager =
      ThemeColorsSourceManagerFactory::GetForProfile(profile_);
  // Without a manager the stylesheet is still fetched over the network.
  if (!theme_colors_manager) {
    return;
  }
  theme_colors_manager->PopulateLocalResourceLoaderConfig(
      config, requesting_origin, web_ui()->GetWebContents());
}

void OmniboxPopupUI::OnColorProviderChanged() {
  if (popup_handler_) {
    popup_handler_->NotifyDefaultSearchProviderChanged();
  }
}

void OmniboxPopupUI::BindInterface(
    content::RenderFrameHost* host,
    mojo::PendingReceiver<searchbox::mojom::PageHandlerFactory>
        pending_page_handler) {
  if (searchbox_page_factory_receiver_.is_bound()) {
    searchbox_page_factory_receiver_.reset();
  }
  searchbox_page_factory_receiver_.Bind(std::move(pending_page_handler));
}

void OmniboxPopupUI::CreatePageHandler(
    mojo::PendingRemote<searchbox::mojom::Page> page,
    mojo::PendingReceiver<searchbox::mojom::PageHandler> pending_page_handler) {
  auto* omnibox_controller =
      OmniboxPopupWebContentsHelper::GetOrCreateForWebContents(
          web_ui()->GetWebContents())
          ->get_omnibox_controller();
  CHECK(omnibox_controller);

  MetricsReporterService* metrics_reporter_service =
      MetricsReporterService::GetFromWebContents(web_ui()->GetWebContents());
  if (omnibox::ShouldUseWebUIOmniboxFullHandler()) {
    ChromeOmniboxClient* client =
        static_cast<ChromeOmniboxClient*>(omnibox_controller->client());
    CHECK(client);
    omnibox_handler_ = std::make_unique<WebuiOmniboxFullHandler>(
        std::move(pending_page_handler), std::move(page), profile_,
        web_ui()->GetWebContents(),
        std::make_unique<ChromeOmniboxClient>(
            client->GetLocationBar(), client->browser(), client->profile()));
  } else {
    omnibox_handler_ = std::make_unique<WebuiOmniboxHandler>(
        std::move(pending_page_handler), std::move(page),
        metrics_reporter_service->metrics_reporter(), omnibox_controller,
        profile_, web_ui()->GetWebContents());
  }
}

void OmniboxPopupUI::BindInterface(
    mojo::PendingReceiver<omnibox_popup::mojom::PageHandlerFactory> receiver) {
  popup_page_factory_receiver_.reset();
  popup_page_factory_receiver_.Bind(std::move(receiver));
}

void OmniboxPopupUI::CreatePageHandler(
    mojo::PendingRemote<omnibox_popup::mojom::Page> page,
    mojo::PendingReceiver<omnibox_popup::mojom::PageHandler> receiver) {
  auto* omnibox_controller =
      OmniboxPopupWebContentsHelper::GetOrCreateForWebContents(
          web_ui()->GetWebContents())
          ->get_omnibox_controller();
  CHECK(omnibox_controller);

  popup_handler_ = std::make_unique<OmniboxPopupHandler>(
      std::move(receiver), std::move(page), web_ui()->GetWebContents(),
      omnibox_controller);
  popup_handler_->set_embedder(embedder());
  if (omnibox_controller->edit_model()) {
    if (auto* popup_view = omnibox_controller->edit_model()->popup_view()) {
      // Notify the popup view after `popup_handler_` is assigned so
      // `GetPopupHandler()` is valid during synchronous `OnPopupHandlerReady()`
      // callbacks.
      popup_view->OnPopupHandlerReady();
    }
  }
}

void OmniboxPopupUI::SetSearchboxHandlerDelegate(
    SearchboxHandler::Delegate* delegate) {
  searchbox_handler_delegate_ = delegate;
}

void OmniboxPopupUI::DetachFromWindow() {
  if (omnibox_handler_) {
    // The full WebUI popup's handler is bound to one window.
    CHECK(!omnibox::ShouldUseWebUIOmniboxFullHandler());
    static_cast<WebuiOmniboxHandler*>(omnibox_handler_.get())
        ->DetachFromOmniboxController();
  }
  if (popup_handler_) {
    popup_handler_->DetachFromOmniboxController();
  }
  // Leaves no pointer into the old window, which may close before the popup
  // is attached to another one.
  OmniboxPopupWebContentsHelper::GetOrCreateForWebContents(
      web_ui()->GetWebContents())
      ->set_omnibox_controller(nullptr);
}

void OmniboxPopupUI::AttachToWindow(OmniboxController* omnibox_controller) {
  CHECK(omnibox_controller);
  // The handlers read the controller from the helper.
  OmniboxPopupWebContentsHelper::GetOrCreateForWebContents(
      web_ui()->GetWebContents())
      ->set_omnibox_controller(omnibox_controller);
  if (omnibox_handler_) {
    static_cast<WebuiOmniboxHandler*>(omnibox_handler_.get())
        ->AttachToOmniboxController(omnibox_controller);
  }
  if (popup_handler_) {
    popup_handler_->AttachToOmniboxController(omnibox_controller);
  }
}

bool OmniboxPopupUI::CanMoveToAnotherWindow() const {
  // Shuttle: the AI Mode popup and Drive uploads are removed, so there is no
  // per-window work a move could lose.
  return true;
}
