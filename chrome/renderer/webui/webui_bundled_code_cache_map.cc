// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/webui/webui_bundled_code_cache_map.h"

#include <optional>

#include "ui/webui/buildflags.h"
#include "url/gurl.h"

#if BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)
#include <string_view>

#include "base/containers/span.h"
#include "content/public/common/url_constants.h"
#include "ui/base/webui/resource_path.h"
#include "ui/webui/resources/grit/webui_code_cache_resources_map.h"
#endif  // BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)

namespace webui {

#if BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)
namespace {

constexpr std::string_view kCodeCacheSuffix = ".code_cache";

// Linearly scans `resources` because GRIT's generated `ResourcePath` arrays are
// unsorted. Each lookup is scoped to a single host's bundle (typically a
// handful of bundled chunks) and checks length before comparing paths, avoiding
// per-renderer heap allocations or runtime map construction.
std::optional<int> FindResourceId(base::span<const ResourcePath> resources,
                                  std::string_view resource_path) {
  const size_t expected_length = resource_path.size() + kCodeCacheSuffix.size();
  for (const ResourcePath& entry : resources) {
    std::string_view entry_path(entry.path);
    if (entry_path.size() == expected_length &&
        entry_path.starts_with(resource_path) &&
        entry_path.ends_with(kCodeCacheSuffix)) {
      return entry.id;
    }
  }
  return std::nullopt;
}

}  // namespace
#endif  // BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)

std::optional<int> GetWebUIBundledCodeCacheResourceId(
    [[maybe_unused]] const GURL& webui_resource_url) {
#if BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)
  if (!webui_resource_url.is_valid()) {
    return std::nullopt;
  }

  // Reject root URLs with no resource path (e.g. "chrome://resources/", where
  // `path` is "/") and non-hierarchical URLs before stripping the leading '/'.
  std::string_view path = webui_resource_url.path();
  if (!path.starts_with('/') || path.size() <= 1) {
    return std::nullopt;
  }
  path.remove_prefix(1);

  const std::string_view scheme = webui_resource_url.scheme();
  const std::string_view host = webui_resource_url.host();
  if (host == content::kChromeUIResourcesHost &&
      (scheme == content::kChromeUIScheme ||
       scheme == content::kChromeUIUntrustedScheme)) {
    return FindResourceId(kWebuiCodeCacheResources, path);
  }

  // Shuttle: the chrome:// side panel, WebUI toolbar and NTP code cache
  // bundles are pruned; only chrome://resources has a bundled code cache.
#endif  // BUILDFLAG(ENABLE_WEBUI_GENERATE_CODE_CACHE)
  return std::nullopt;
}

}  // namespace webui
