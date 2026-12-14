// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import '/strings.m.js';
import '//resources/js/profile_load_time_data.js';
import './app.js';
import './full_app.js';

export {SearchboxBrowserProxy} from '//resources/cr_components/searchbox/searchbox_browser_proxy.js';
export {sanitizeTextForPaste, stripJavascriptSchemas} from '//resources/cr_components/searchbox/utils.js';
export {UrlDeemphasisMode, type UrlEmphasis} from '//resources/mojo/components/omnibox/browser/searchbox.mojom-webui.js';
export {OmniboxPopupAppElement} from './app.js';
export {OmniboxFullAppElement} from './full_app.js';
export {browserProxyFactory as omniboxPopupBrowserProxyFactory, MatchesUpdate, OmniboxEscapeAction, type OmniboxInputState, PageCallbackRouter as OmniboxPopupPageCallbackRouter, PageHandlerRemote as OmniboxPopupPageHandlerRemote, PageRemote as OmniboxPopupPageRemote} from './omnibox_popup.mojom-webui.js';
export {OmniboxPopupSearchboxElement} from './omnibox_popup_searchbox.js';
export {DeleteEdit, InsertEdit, MergeType, ReplaceEdit, TextfieldModel} from './textfield_model.js';
export type {Edit, SelectionRange} from './textfield_model.js';
