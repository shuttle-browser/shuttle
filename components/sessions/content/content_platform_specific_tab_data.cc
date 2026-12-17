// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/sessions/content/content_platform_specific_tab_data.h"

#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"

namespace sessions {

content::SessionStorageNamespaceHandle* SessionStorageNamespaceForTab(
    content::WebContents* web_contents) {
  const auto& config =
      web_contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig();
  auto& controller = web_contents->GetController();
  if (config.is_default()) {
    return controller.GetDefaultSessionStorageNamespace();
  }
  const auto& namespaces = controller.GetSessionStorageNamespaceMap();
  const auto found = namespaces.find(config);
  return found != namespaces.end() ? found->second.get() : nullptr;
}

ContentPlatformSpecificTabData::ContentPlatformSpecificTabData(
    content::WebContents* web_contents)
    : session_storage_namespace_(SessionStorageNamespaceForTab(web_contents)) {}

ContentPlatformSpecificTabData::ContentPlatformSpecificTabData() = default;
ContentPlatformSpecificTabData::~ContentPlatformSpecificTabData() = default;

}  // namespace sessions
