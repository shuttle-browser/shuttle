// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/safe_browsing/core/common/safe_browsing_policy_handler.h"

#include "base/check_op.h"
#include "components/prefs/pref_service.h"
#include "components/safe_browsing/core/common/safe_browsing_prefs.h"

namespace safe_browsing {

// static
SafeBrowsingPolicyHandler::ProtectionLevel
SafeBrowsingPolicyHandler::GetSafeBrowsingProtectionLevel(
    const PrefService* pref_sevice) {
  bool safe_browsing_enhanced =
      pref_sevice->GetBoolean(prefs::kSafeBrowsingEnhanced);
  bool safe_browsing_enabled =
      pref_sevice->GetBoolean(prefs::kSafeBrowsingEnabled);

  if (safe_browsing_enhanced)
    return ProtectionLevel::kEnhancedProtection;

  if (safe_browsing_enabled)
    return ProtectionLevel::kStandardProtection;

  return ProtectionLevel::kNoProtection;
}

// static
bool SafeBrowsingPolicyHandler::IsSafeBrowsingProtectionLevelSetByPolicy(
    const PrefService* pref_service) {
  bool is_safe_browsing_enabled_managed =
      pref_service->IsManagedPreference(prefs::kSafeBrowsingEnabled);
  bool is_safe_browsing_enhanced_managed =
      pref_service->IsManagedPreference(prefs::kSafeBrowsingEnhanced);
  DCHECK_EQ(is_safe_browsing_enabled_managed,
            is_safe_browsing_enhanced_managed);
  return is_safe_browsing_enabled_managed && is_safe_browsing_enhanced_managed;
}

}  // namespace safe_browsing
