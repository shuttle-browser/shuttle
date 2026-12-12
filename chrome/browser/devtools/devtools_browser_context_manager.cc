// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/devtools/devtools_browser_context_manager.h"

#include "base/no_destructor.h"
#include "chrome/browser/profiles/profile_manager.h"

#if BUILDFLAG(IS_ANDROID)
// Must come after all headers that specialize FromJniType() / ToJniType().
#include "chrome/android/chrome_jni_headers/DevToolsBrowserContextTabModel_jni.h"
#endif  // BUILDFLAG(IS_ANDROID)

namespace {

// Returns the profile backing the default browser context, or nullptr if the
// last used profile can't be loaded (for example because its directory can't
// be created or is scheduled for deletion).
Profile* GetDefaultProfile() {
  Profile* profile = ProfileManager::GetLastUsedProfile();
  return profile ? profile->GetOriginalProfile() : nullptr;
}

}  // namespace

DevToolsBrowserContextManager::DevToolsBrowserContextManager() = default;

DevToolsBrowserContextManager::~DevToolsBrowserContextManager() = default;

// static
DevToolsBrowserContextManager& DevToolsBrowserContextManager::GetInstance() {
  static base::NoDestructor<DevToolsBrowserContextManager> instance;
  return *instance;
}

Profile* DevToolsBrowserContextManager::GetProfileById(
    const std::string& context_id) {
  if (Profile* default_profile = GetDefaultProfile();
      default_profile && context_id == default_profile->UniqueId()) {
    return default_profile;
  }
  return nullptr;
}

content::BrowserContext* DevToolsBrowserContextManager::CreateBrowserContext() {
  return nullptr;
}

#if BUILDFLAG(IS_ANDROID)
tabs::TabInterface* DevToolsBrowserContextManager::CreateTabForBrowserContext(
    Profile* otr_profile,
    std::unique_ptr<content::WebContents> web_contents) {
  CHECK(otr_profile);
  CHECK(web_contents);
  CHECK(chrome::android::ShouldOpenIncognitoAsWindow());
  CHECK(chrome::android::IsJavaDrivenFeatureEnabled(
      chrome::android::kEnforceIncognitoIsolation));
  const std::string context_id = otr_profile->UniqueId();
  if (!otr_profiles_.contains(context_id)) {
    return nullptr;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedJavaLocalRef<jobject> tab_model_ref;
  bool created = false;
  if (auto it = otr_tab_models_.find(context_id); it != otr_tab_models_.end()) {
    tab_model_ref.Reset(it->second);
  } else {
    // Lazily create the offscreen OTR TabModel on first tab creation so an
    // empty BrowserContext does not register an OTR TabModel in TabModelList.
    tab_model_ref =
        Java_DevToolsBrowserContextTabModel_create(env, otr_profile);
    if (!otr_profiles_.contains(context_id)) {
      Java_DevToolsBrowserContextTabModel_destroy(env, tab_model_ref);
      return nullptr;
    }
    otr_tab_models_.emplace(
        context_id,
        base::android::ScopedJavaGlobalRef<jobject>(env, tab_model_ref));
    created = true;
  }
  TabAndroid* new_tab = Java_DevToolsBrowserContextTabModel_createTab(
      env, tab_model_ref, web_contents.get());
  if (!new_tab) {
    if (created) {
      if (auto it = otr_tab_models_.find(context_id);
          it != otr_tab_models_.end()) {
        base::android::ScopedJavaGlobalRef<jobject> tab_model =
            std::move(it->second);
        otr_tab_models_.erase(it);
        Java_DevToolsBrowserContextTabModel_destroy(env, tab_model);
      }
    }
    return nullptr;
  }
  // Java assumes ownership of the WebContents on successful Tab creation.
  web_contents.release();
  return new_tab;
}
#endif  // BUILDFLAG(IS_ANDROID)

std::vector<base::WeakPtr<content::BrowserContext>>
DevToolsBrowserContextManager::GetBrowserContexts() {
  return {};
}

content::BrowserContext*
DevToolsBrowserContextManager::GetDefaultBrowserContext() {
  // Do not force profile loading (or it will blow up if called on shutdown).
  auto* last_profile = ProfileManager::GetLastUsedProfileIfLoaded();
  return last_profile ? last_profile->GetOriginalProfile() : nullptr;
}

void DevToolsBrowserContextManager::DisposeBrowserContext(
    content::BrowserContext* context,
    content::DevToolsManagerDelegate::DisposeCallback callback) {
  std::move(callback).Run(false, "No such browser context");
}

#if BUILDFLAG(IS_ANDROID)
DEFINE_JNI(DevToolsBrowserContextTabModel)
#endif  // BUILDFLAG(IS_ANDROID)
