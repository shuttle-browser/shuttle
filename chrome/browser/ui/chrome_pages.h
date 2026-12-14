// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_CHROME_PAGES_H_
#define CHROME_BROWSER_UI_CHROME_PAGES_H_

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/values.h"
#include "build/branding_buildflags.h"
#include "build/build_config.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/signin/public/base/signin_buildflags.h"
#include "url/gurl.h"

namespace apps {
enum class LaunchSource;
}

namespace safe_browsing {
enum class SafeBrowsingSettingReferralMethod;
}

namespace signin {
enum class ConsentLevel;
}  // namespace signin


class BrowserWindowInterface;
class Profile;

namespace chrome {

// Sources of requests to show the help tab.
enum class HelpSource {
  // Keyboard accelerators.
  kKeyboard,

  // Menus (e.g. app menu or Chrome OS system menu).
  kMenu,

  // WebHID help center article.
  kWebHID,

  // WebUI (the "About" page).
  kWebUI,

#if BUILDFLAG(IS_CHROMEOS)
  // WebUI (the OS "About" page).
  kWebUIChromeOS,
#endif

  // WebUSB help center article.
  kWebUSD,
};

void ShowHistory(BrowserWindowInterface* browser, const std::string& host_name);
void ShowHistory(BrowserWindowInterface* browser);
void ShowHistorySubPage(BrowserWindowInterface* browser,
                        std::string_view sub_page);
void ShowDownloads(BrowserWindowInterface* browser);
void ShowExtensions(BrowserWindowInterface* browser,
                    const std::string& extension_to_highlight = std::string());

void ShowHelp(BrowserWindowInterface* browser, HelpSource source);
void ShowHelpForProfile(Profile* profile, HelpSource source);
#if BUILDFLAG(GOOGLE_CHROME_BRANDING)
void ShowChromeTips(BrowserWindowInterface* browser);
void ShowChromeWhatsNew(BrowserWindowInterface* browser);
#endif
void LaunchReleaseNotes(Profile* profile, apps::LaunchSource source);
void ShowChromeEnterpriseReleaseNotes(BrowserWindowInterface* browser);
void ShowBetaForum(BrowserWindowInterface* browser);
void ShowSlow(BrowserWindowInterface* browser);

// Constructs a settings GURL for the specified |sub_page|.
GURL GetSettingsUrl(std::string_view sub_page);

// Constructs a history GURL for the specified `sub_page`.
GURL GetHistoryUrl(std::string_view sub_page);

// Returns true if |browser| is a trusted popup window containing a page with
// matching |scheme| (or any trusted popup if |scheme| is empty).
bool IsTrustedPopupWindowWithScheme(const BrowserWindowInterface* browser,
                                    const std::string& scheme);

// Various things that open in a settings UI.
// NOTE: For Chrome OS settings, use SettingsWindowManager::ShowOSSettings().
void ShowSettings(BrowserWindowInterface* browser);
void ShowSettingsSubPage(BrowserWindowInterface* browser,
                         std::string_view sub_page);
void ShowSettingsSubPageForProfile(Profile* profile, std::string_view sub_page);
void ShowContentSettingsExceptions(BrowserWindowInterface* browser,
                                   ContentSettingsType content_settings_type);
void ShowContentSettingsExceptionsForProfile(
    Profile* profile,
    ContentSettingsType content_settings_type);

void ShowSiteSettings(Profile* profile, const GURL& url);
void ShowSiteSettings(BrowserWindowInterface* browser, const GURL& url);

void ShowSiteSettingsFileSystem(Profile* profile, const GURL& url);
void ShowSiteSettingsFileSystem(BrowserWindowInterface* browser,
                                const GURL& url);

void ShowContentSettings(BrowserWindowInterface* browser,
                         ContentSettingsType content_settings_type);
void ShowSettingsSubPageInTabbedBrowser(BrowserWindowInterface* browser,
                                        std::string_view sub_page);
void ShowClearBrowsingDataDialog(BrowserWindowInterface* browser);
void ShowSafeBrowsingEnhancedProtection(BrowserWindowInterface* browser);
void ShowSafeBrowsingEnhancedProtectionWithIph(
    BrowserWindowInterface* browser,
    safe_browsing::SafeBrowsingSettingReferralMethod referral_method);
void ShowAboutChrome(BrowserWindowInterface* browser);
void ShowSearchEngineSettings(BrowserWindowInterface* browser);
void ShowWebStore(BrowserWindowInterface* browser,
                  std::string_view utm_source_value);
void ShowPrivacySandboxSettings(BrowserWindowInterface* browser);
void ShowPrivacySandboxAdMeasurementSettings(BrowserWindowInterface* browser);

#if BUILDFLAG(ENABLE_DICE_SUPPORT)
// Shows the UI to edit the profile name, avatar and theme color: the profile
// customization dialog if `switches::IsManageProfileDialogEnabled()`, or
// chrome://settings/manageProfile otherwise. Does nothing if the profile of
// `browser` is not a regular profile.
// TODO(crbug.com/585482119): Move next to the dialog once the settings page is
// removed.
void ShowEditProfile(BrowserWindowInterface* browser);
// Same as `ShowEditProfile()`, in a tabbed browser of `profile`, which is
// opened if there is none.
void ShowEditProfileForProfile(Profile* profile);
#endif  // BUILDFLAG(ENABLE_DICE_SUPPORT)


// Shows the enterprise management info page in a browser tab.
void ShowEnterpriseManagementPageInTabbedBrowser(
    BrowserWindowInterface* browser);


}  // namespace chrome

#endif  // CHROME_BROWSER_UI_CHROME_PAGES_H_
