// Copyright 2016 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

/**
 * @fileoverview A helper object used from the "About" section to interact with
 * the browser.
 */

import {sendWithPromise} from 'chrome://resources/js/cr.js';

/**
 * Enumeration of all possible update statuses. The string literals must match
 * the ones defined at |AboutHandler::UpdateStatusToString|.
 * @enum {string}
 */
export enum UpdateStatus {
  CHECKING = 'checking',
  UPDATING = 'updating',
  NEARLY_UPDATED = 'nearly_updated',
  UPDATED = 'updated',
  FAILED = 'failed',
  FAILED_HTTP = 'failed_http',
  FAILED_DOWNLOAD = 'failed_download',
  DISABLED = 'disabled',
  DISABLED_BY_ADMIN = 'disabled_by_admin',
  NEED_PERMISSION_TO_UPDATE = 'need_permission_to_update',
}

// <if expr="_google_chrome and is_macosx">
export interface PromoteUpdaterStatus {
  hidden: boolean;
  disabled: boolean;
  actionable: boolean;
  text?: string;
}
// </if>

export interface UpdateStatusChangedEvent {
  status: UpdateStatus;
  progress?: number;
  message?: string;
  connectionTypes?: string;
  version?: string;
  size?: string;
}


// Shuttle: the new-release check (shuttle::UpdateChecker::GetStatus).
export interface ShuttleUpdateStatus {
  currentVersion: string;
  supported: boolean;
  enabled: boolean;
  checking: boolean;
  latestVersion: string;
  updateAvailable: boolean;
  lastCheck: string;
  failed: boolean;
  dismissedVersion: string;
  downloadUrl: string;
}

export interface AboutPageBrowserProxy {
  /**
   * Indicates to the browser that the page is ready.
   */
  pageReady(): void;

  /**
   * Request update status from the browser. It results in one or more
   * 'update-status-changed' WebUI events.
   */
  refreshUpdateStatus(): void;

  /** Opens the help page. */
  openHelpPage(): void;

  // <if expr="_google_chrome">
  /**
   * Opens the feedback dialog.
   */
  openFeedbackDialog(): void;

  // </if>

  // <if expr="_google_chrome and is_macosx">
  /**
   * Triggers setting up auto-updates for all users.
   */
  promoteUpdater(): void;
  // </if>

  // Shuttle: the update check. Null in profiles without agents.
  getShuttleUpdateStatus(): Promise<ShuttleUpdateStatus|null>;
  setShuttleUpdateCheckEnabled(enabled: boolean): void;
  // Resolves with the status once the check finished.
  checkShuttleUpdateNow(): Promise<ShuttleUpdateStatus|null>;
}

export class AboutPageBrowserProxyImpl implements AboutPageBrowserProxy {
  getShuttleUpdateStatus(): Promise<ShuttleUpdateStatus|null> {
    return sendWithPromise('getShuttleUpdateStatus');
  }

  setShuttleUpdateCheckEnabled(enabled: boolean) {
    chrome.send('setShuttleUpdateCheckEnabled', [enabled]);
  }

  checkShuttleUpdateNow(): Promise<ShuttleUpdateStatus|null> {
    return sendWithPromise('checkShuttleUpdateNow');
  }

  pageReady() {
    chrome.send('aboutPageReady');
  }

  refreshUpdateStatus() {
    chrome.send('refreshUpdateStatus');
  }

  // <if expr="_google_chrome and is_macosx">
  promoteUpdater() {
    chrome.send('promoteUpdater');
  }
  // </if>

  openHelpPage() {
    chrome.send('openHelpPage');
  }

  // <if expr="_google_chrome">
  openFeedbackDialog() {
    chrome.send('openFeedbackDialog');
  }
  // </if>

  static getInstance(): AboutPageBrowserProxy {
    return instance || (instance = new AboutPageBrowserProxyImpl());
  }

  static setInstance(obj: AboutPageBrowserProxy) {
    instance = obj;
  }
}

let instance: AboutPageBrowserProxy|null = null;
