// Copyright 2021 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/printing/prefs_util.h"

#include <optional>

#include "base/values.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "printing/buildflags/buildflags.h"

#if BUILDFLAG(ENABLE_OOP_PRINTING)
#include "base/feature_list.h"
#include "chrome/browser/browser_process.h"
#include "components/prefs/pref_service.h"
#include "printing/printing_features.h"
#endif

namespace printing {

#if BUILDFLAG(ENABLE_OOP_PRINTING)
std::optional<bool> OopPrintingPref() {
  // Check for policy override.  Do no support dynamic refresh, cache and reuse
  // the value from the first check.
  static const auto policy_override = []() -> std::optional<bool> {
    PrefService* local_state = g_browser_process->local_state();
    if (local_state &&
        local_state->HasPrefPath(prefs::kOopPrintDriversAllowedByPolicy)) {
      return local_state->GetBoolean(prefs::kOopPrintDriversAllowedByPolicy);
    }
    return std::nullopt;
  }();
  return policy_override;
}
#endif

}  // namespace printing
