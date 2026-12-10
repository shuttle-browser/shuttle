// Copyright 2022 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_WEBUI_OMNIBOX_POPUP_OMNIBOX_POPUP_UI_H_
#define CHROME_BROWSER_UI_WEBUI_OMNIBOX_POPUP_OMNIBOX_POPUP_UI_H_

#include <memory>
#include <utility>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/ui/webui/omnibox_popup/mojom/omnibox_popup.mojom.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_web_ui_controller.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_webui_config.h"
#include "chrome/common/webui_url_constants.h"
#include "components/omnibox/browser/searchbox.mojom.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/url_constants.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "ui/webui/mojo_web_ui_controller.h"

class Profile;

class OmniboxController;
class OmniboxPopupHandler;
class OmniboxPopupUI;
class SearchboxHandler;
struct OmniboxPopupWindowContext;

class OmniboxPopupUIConfig
    : public DefaultTopChromeWebUIConfig<OmniboxPopupUI> {
 public:
  OmniboxPopupUIConfig()
      : DefaultTopChromeWebUIConfig(content::kChromeUIScheme,
                                    chrome::kChromeUIOmniboxPopupHost) {}

  // content::WebUIConfig:
  bool IsWebUIEnabled(content::BrowserContext* browser_context) override;
  bool ShouldCrashOnJavascriptErrorInDevelopmentBuild() const override;
};

// The Web UI controller for the chrome://omnibox-popup.top-chrome.
class OmniboxPopupUI : public TopChromeWebUIController,
                       public omnibox_popup::mojom::PageHandlerFactory,
                       public searchbox::mojom::PageHandlerFactory,
                       public content::WebContentsObserver {
 public:
  explicit OmniboxPopupUI(content::WebUI* web_ui);
  OmniboxPopupUI(const OmniboxPopupUI&) = delete;
  OmniboxPopupUI& operator=(const OmniboxPopupUI&) = delete;
  ~OmniboxPopupUI() override;

  // content::WebUIController:
  void PopulateLocalResourceLoaderConfig(
      blink::mojom::LocalResourceLoaderConfig* config,
      const url::Origin& requesting_origin) override;

  // content::WebContentsObserver:
  void OnColorProviderChanged() override;

  // Returns the loadTimeData values that depend on `profile`, the profile of
  // the window that shows the popup. See AddProfileLoadTimeData().
  static base::DictValue GetProfileLoadTimeData(Profile* profile);

  // Instantiates the implementor of the searchbox::mojom::PageHandlerFactory
  // mojo interface passing the pending receiver that will be internally bound.
  void BindInterface(content::RenderFrameHost* host,
                     mojo::PendingReceiver<searchbox::mojom::PageHandlerFactory>
                         pending_page_handler);
  SearchboxHandler* omnibox_handler() {
    return omnibox_handler_.get();
  }

  // omnibox_popup::mojom::PageHandlerFactory:
  void BindInterface(
      mojo::PendingReceiver<omnibox_popup::mojom::PageHandlerFactory> receiver);
  void CreatePageHandler(
      mojo::PendingRemote<omnibox_popup::mojom::Page> page,
      mojo::PendingReceiver<omnibox_popup::mojom::PageHandler> receiver)
      override;

  OmniboxPopupHandler* popup_handler() {
    return const_cast<OmniboxPopupHandler*>(
        std::as_const(*this).popup_handler());
  }
  const OmniboxPopupHandler* popup_handler() const {
    return popup_handler_.get();
  }


  // searchbox::mojom::PageHandlerFactory:
  void CreatePageHandler(
      mojo::PendingRemote<searchbox::mojom::Page> page,
      mojo::PendingReceiver<searchbox::mojom::PageHandler> handler) override;

  static constexpr std::string_view GetWebUIName() { return "OmniboxPopup"; }

  // Attaches the popup in `web_contents` to the window described by
  // `context`, on first load and when the popup moves to another browser
  // window of the same profile. Works before the page has committed, when
  // `web_contents` has no `OmniboxPopupUI` yet: the handlers the page creates
  // later read `context` from `OmniboxPopupWebContentsHelper`. If the page
  // has handlers, they are rebound to the window and send its results and
  // selection to the page if it has any.
  static void AttachToWindow(content::WebContents* web_contents,
                             const OmniboxPopupWindowContext& context);
  // Detaches the popup in `web_contents` from its current window. Must run
  // while the old window still embeds the popup: the handlers stop observing
  // that window's omnibox and tabs, the AI Mode popup's own autocomplete stops,
  // and the contextual session, which holds context from the old window, is
  // dropped. Afterwards the WebUI keeps no pointer into the old window, so it
  // may close before `AttachToWindow()` runs. Not supported for the full WebUI
  // omnibox popup with `WebuiOmniboxFullHandler`.
  static void DetachFromWindow(content::WebContents* web_contents);

  // Returns whether the handlers hold no work for the current window that a
  // move would lose.
  bool CanMoveToAnotherWindow() const;

  // When the popup was last hidden, in any window, or null if it was never
  // shown. Moves with the page.
  base::TimeTicks last_hidden_time() const { return last_hidden_time_; }
  void set_last_hidden_time(base::TimeTicks time) { last_hidden_time_ = time; }

 private:
  // Rebinds the page's handlers to the window described by `context`. Called
  // by `AttachToWindow()`.
  void OnAttachedToWindow(const OmniboxPopupWindowContext& context);
  // Makes the page's handlers drop the state of the window they are bound to.
  // Called by `DetachFromWindow()`.
  void OnDetachedFromWindow();
  // For a popup hosted in a tab, rebinds the page's handlers when the tab
  // leaves its window (`omnibox_controller` is null) or lands in another one.
  void OnTabWindowChanged(OmniboxController* omnibox_controller);

  // The profile of the window showing the popup.
  raw_ptr<Profile> profile_;

  std::unique_ptr<SearchboxHandler> omnibox_handler_;

  std::unique_ptr<OmniboxPopupHandler> popup_handler_;
  mojo::Receiver<omnibox_popup::mojom::PageHandlerFactory>
      popup_page_factory_receiver_{this};

  mojo::Receiver<searchbox::mojom::PageHandlerFactory>
      searchbox_page_factory_receiver_{this};

  base::CallbackListSubscription tab_window_changed_subscription_;

  base::TimeTicks last_hidden_time_;
  WEB_UI_CONTROLLER_TYPE_DECL();
};

#endif  // CHROME_BROWSER_UI_WEBUI_OMNIBOX_POPUP_OMNIBOX_POPUP_UI_H_
