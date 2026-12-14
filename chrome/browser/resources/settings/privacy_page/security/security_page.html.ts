// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {html} from 'chrome://resources/lit/v3_0/lit.rollup.js';

import {HttpsFirstModeSetting} from './security_page.js';
import type {SettingsSecurityPageElement} from './security_page.js';

export function getHtml(this: SettingsSecurityPageElement) {
  return html`<!--_html_template_start_-->
<settings-subpage page-title="$i18n{securityPageTitle}"
    learn-more-url="$i18n{safeBrowsingHelpCenterURL}"
    route-path="${this.routePath}">
  ${this.enableHttpsFirstModeNewSettings_ ? html`
    <div id="secureConnectionsSection">
      <h2 class="cr-title-text">$i18n{secureConnectionsSectionTitle}</h2>
      <settings-toggle-button id="httpsFirstModeToggle" class="cr-row first"
          pref-key="generated.https_first_mode_enabled"
          label="$i18n{httpsOnlyModeTitle}"
          sub-label="${this.getHttpsFirstModeSubLabel_()}"
          .numericUncheckedValues="${this.httpsFirstModeUncheckedValues_}"
          .numericCheckedValue="${HttpsFirstModeSetting.ENABLED_BALANCED}">
      </settings-toggle-button>
      <cr-collapse id="httpsFirstModeRadioGroupCollapse"
          ?opened="${this.isHttpsFirstModeExpanded_()}">
        <div class="cr-row continuation https-first-mode-radio-group">
          <settings-radio-group id="httpsFirstModeRadioGroup"
              pref-key="generated.https_first_mode_enabled">
            <controlled-radio-button id="httpsFirstModeEnabledBalanced"
                name="${this.getName_(HttpsFirstModeSetting.ENABLED_BALANCED)}"
                pref-key="generated.https_first_mode_enabled"
                label="$i18n{httpsFirstModeEnabledBalancedLabel}"
                class="list-item">
            </controlled-radio-button>
            <controlled-radio-button id="httpsFirstModeEnabledStrict"
                name="${this.getName_(HttpsFirstModeSetting.ENABLED_FULL)}"
                pref-key="generated.https_first_mode_enabled"
                label="$i18n{httpsFirstModeEnabledStrictLabel}"
                class="list-item">
              <div class="cr-secondary-text">
                $i18n{httpsFirstModeEnabledStrictSubLabel}
              </div>
            </controlled-radio-button>
          </settings-radio-group>
        </div>
      </cr-collapse>
    </div>
  ` : ''}
  <div class="cr-row first">
    <h2 class="cr-title-text">$i18n{advancedPageTitle}</h2>
  </div>
  ${!this.enableHttpsFirstModeNewSettings_ ? html`
    <settings-toggle-button id="httpsOnlyModeToggle"
        pref-key="generated.https_first_mode_enabled"
        label="$i18n{httpsOnlyModeTitle}"
        sub-label="${this.getHttpsFirstModeSubLabel_()}"
        .numericCheckedValue="${HttpsFirstModeSetting.ENABLED_FULL}">
    </settings-toggle-button>
<if expr="not is_chromeos">
    ${this.showSecureDnsSetting_ ? html`
      <settings-secure-dns id="secureDnsSettingOld"></settings-secure-dns>
    ` : ''}
</if>
  ` : ''}
<if expr="not is_chromeos">
  ${this.enableHttpsFirstModeNewSettings_ && this.showSecureDnsSetting_ ?
      html`
    <settings-secure-dns class="hr" id="secureDnsSettingNew">
    </settings-secure-dns>
  ` : ''}
</if>
<if expr="is_chromeos">
  ${this.showSecureDnsSettingLink_ ? html`
    <cr-link-row id="openChromeOSSecureDnsSettings"
        @click="${this.onOpenChromeOsSecureDnsSettingsClick_}"
        label="$i18n{openChromeOSSecureDnsSettingsLabel}" external>
    </cr-link-row>
  ` : ''}
</if>
  <cr-link-row id="javascriptOptimizerSettingLink" class="hr"
      @click="${this.onJavascriptOptimizerSettingsClick_}"
      label="$i18n{securityJavascriptOptimizerLinkTitle}"
      sub-label="${this.javascriptOptimizerSubLabel_}"
      role-description="$i18n{subpageArrowRoleDescription}">
  </cr-link-row>
  ${this.enableSecurityKeysSubpage_ ? html`
    <cr-link-row id="securityKeysSubpageTrigger" class="hr"
        label="$i18n{securityKeysTitle}" sub-label="$i18n{securityKeysDesc}"
        @click="${this.onSecurityKeysClick_}"
        role-description="$i18n{subpageArrowRoleDescription}">
    </cr-link-row>
  ` : ''}

  <cr-link-row id="manageCertificatesLinkRow" class="hr"
      role-description="$i18n{subpageArrowRoleDescription}"
      label="$i18n{manageCertificates}"
      sub-label="$i18n{manageCertificatesDescription}"
      @click="${this.onManageCertificatesClick_}" external>
  </cr-link-row>

  <cr-link-row id="advancedProtectionProgramLink" class="hr"
      label="$i18n{advancedProtectionProgramTitle}"
      sub-label="$i18n{advancedProtectionProgramDesc}"
      @click="${this.onAdvancedProtectionProgramLinkClick_}" external>
  </cr-link-row>
</settings-subpage>
<!--_html_template_end_-->`;
}
