// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OMNIBOX_OMNIBOX_NEXT_FEATURES_H_
#define CHROME_BROWSER_UI_OMNIBOX_OMNIBOX_NEXT_FEATURES_H_

#include "base/feature_list.h"
#include "base/metrics/field_trial_params.h"

namespace omnibox {

namespace internal {
// The `internal` namespace contains implementation details for omnibox
// features. It is exposed only for use by about_flags.cc and in unit tests.
//
// DO NOT USE THESE FEATURE FLAGS DIRECTLY.
//
// These flags are placed in `internal` to signify that they often require
// specific initialization sequences
// (e.g., in `chrome/browser/chrome_browser_interface_binders_webui_parts.h`)
// or have lifecycle-sensitive dependencies that could lead to crashes if
// checked improperly.
//
// USE THE APPROPRIATE HELPER:
// - Use the feature-specific `...FeatureEnabled()` function when you only
//   need to check the raw feature state (appropriate for lifecycle-sensitive
//   code).
// - Use the profile-based `...Enabled(profile)` function for standard UI
//   logic, as it handles necessary eligibility and initialization checks.
//
// If you are adding a new feature that does not have these complex lifecycle
// dependencies, you may define it in the main `omnibox` namespace.

BASE_DECLARE_FEATURE(kWebUIOmniboxPopup);
// TODO(crbug.com/521521553): Remove this feature flag once the
// feature flag is fully rolled out.
BASE_DECLARE_FEATURE(kWebUIOmniboxSimplification);
BASE_DECLARE_FEATURE(kWebUIOmniboxFullPopup);
// Safety guard on `kWebUIOmniboxFullPopup`. When enabled, the full WebUI
// omnibox popup is not used if a screen reader is detected at startup.
BASE_DECLARE_FEATURE(kDisableFullWebuiOmniboxForScreenreaderUsers);

// Returns true if `kWebUIOmniboxFullPopup` is enabled, and it has not been
// suppressed by `kDisableFullWebuiOmniboxForScreenreaderUsers` because a screen
// reader was active the first time this was queried (i.e. at startup). The
// screen reader state is latched on first query for the rest of the session.
// UI and model callers must instead query:
// - `OmniboxPopupPresenterDelegate::is_full_webui_omnibox()`
// - `OmniboxView::IsFullWebUIOmnibox()`
// - `OmniboxViewViews::IsFullWebUIOmniboxReady()`
bool IsWebUIOmniboxFullPopupEnabled();

}  // namespace internal

BASE_DECLARE_FEATURE(kWebUIOmniboxDisableCaretColorAnimation);
BASE_DECLARE_FEATURE(kWebUIOmniboxFullPopupDoubleClick);
BASE_DECLARE_FEATURE(kWebUIOmniboxPopupDebug);
BASE_DECLARE_FEATURE(kWebUIOmniboxPopupSelectionControl);
// Caret animation for omnibox
BASE_DECLARE_FEATURE(kOmniboxAnimatedCaret);
// Enables energy effect in the omnibox.
BASE_DECLARE_FEATURE(kEnergyEffectInOmnibox);
// Prevents closing popup while file chooser is open.
BASE_DECLARE_FEATURE(kOmniboxKeepOpenOnFileSelection);

extern const base::FeatureParam<bool> kWebUIOmniboxPopupDebugSxSParam;

// Whether to show the lens search chip in the composebox.
extern const base::FeatureParam<bool> kShowLensSearchChip;
// If enabled, then LocationBarView hosts the Full WebUI Omnibox in a WebView
// in place of its text field, and the page pops its dropdown out of the
// toolbar with the Unbounded Element API.
extern const base::FeatureParam<bool>
    kWebUIOmniboxFullPopupHostUnboundedInLocationBar;
// For development only: also use the unbounded omnibox with the WebUI location
// bar, which doesn't host the omnibox yet (crbug.com/584371333). Has no effect
// unless `kWebUIOmniboxFullPopupHostUnboundedInLocationBar` is enabled too.
extern const base::FeatureParam<bool>
    kWebUIOmniboxFullPopupHostUnboundedInWebUILocationBar;
extern const base::FeatureParam<bool> kWebUIOmniboxFullPopupMultiline;
// If enabled, the Full WebUI Omnibox shows a button in the input that opens a
// form to file dogfood feedback.
extern const base::FeatureParam<bool> kWebUIOmniboxFullPopupDogfoodFeedback;
// The maximum number of autocomplete result snapshots cached for stale match
// activation.
extern const base::FeatureParam<int> kWebUIOmniboxFullPopupSnapshotCacheSize;

// Returns true if `kWebUIOmniboxPopup` is enabled.
bool IsWebUIOmniboxPopupEnabled();

// Returns true if the webui omnibox should use the WebuiOmniboxFullHandler
bool ShouldUseWebUIOmniboxFullHandler();

// Returns true if `kWebUIOmniboxFullPopupHostUnboundedInLocationBar` is
// enabled, Blink's `kUnboundedElement` feature is on, and the WebUI location
// bar is off (only `LocationBarView` can host the omnibox), unless
// `kWebUIOmniboxFullPopupHostUnboundedInWebUILocationBar` is enabled.
bool ShouldHostUnboundedOmniboxInLocationBar();

// Whether the page, rather than the Views frame, paints the full popup's drop
// shadow. The Views layer and the page must agree exactly: if they disagree
// the shadow margin is either reserved twice or not at all. Call this from
// both sides rather than recombining the underlying flags.
bool ShouldDrawFullPopupShadowInWebUI();

}  // namespace omnibox

#endif  // CHROME_BROWSER_UI_OMNIBOX_OMNIBOX_NEXT_FEATURES_H_
