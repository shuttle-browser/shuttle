// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/storage_access_api/storage_access_metrics.h"

namespace storage_access_api {

// Shuttle: Private Insights (components/private_insights, server-side telemetry)
// is pruned; outcomes are not reported.
void RecordOutcomeToPrivateInsights(content::BrowserContext* browser_context,
                                    RequestOutcome outcome,
                                    const net::SchemefulSite& requesting_site) {
}

}  // namespace storage_access_api
