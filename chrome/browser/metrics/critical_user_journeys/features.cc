// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/metrics/critical_user_journeys/features.h"

#include "base/feature_list.h"

namespace metrics {

BASE_FEATURE(kCriticalUserJourneyService, base::FEATURE_ENABLED_BY_DEFAULT);

// These can be toggled by default as needed.
BASE_FEATURE(kChroMenuSearchJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kClearBrowsingHistoryJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kViewDownloadedFileJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kViewDownloadedFileFromAppMenuJourney,
             base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kPinExtensionJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsGlowupJourneys, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsAppearanceThemesJourney,
             base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsClearBrowsingDataJourney,
             base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsNavIAJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsSearchEngineJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsSitesDashboardJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSettingsSuperchargedSearchJourney,
             base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kCustomizeChromeJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kReadAnythingJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kSplitViewJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kTabSearchJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE(kFocusModeJourney, base::FEATURE_ENABLED_BY_DEFAULT);
BASE_FEATURE_PARAM(base::TimeDelta,
                   kFocusModeMinCompletionDwell,
                   &kFocusModeJourney,
                   base::Seconds(30));

}  // namespace metrics
