// Copyright 2010 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_COCOA_APPLESCRIPT_BROWSERCRAPPLICATION_APPLESCRIPT_H_
#define CHROME_BROWSER_UI_COCOA_APPLESCRIPT_BROWSERCRAPPLICATION_APPLESCRIPT_H_

#import <Foundation/Foundation.h>

#import "chrome/browser/chrome_browser_application_mac.h"

@class WindowAppleScript;

// Represent the top level application scripting object in AppleScript.
@interface BrowserCrApplication (AppleScriptAdditions)

// ----- General -----

// Always returns nil to indicate that it is the root container object.
@property(readonly) NSScriptObjectSpecifier* objectSpecifier;

// ----- Windows -----

// Returns an array of `WindowAppleScript*` of all windows present in the
// application.
@property(readonly) NSArray<WindowAppleScript*>* appleScriptWindows;

// Inserts a window at the beginning.
- (void)insertInAppleScriptWindows:(WindowAppleScript*)aWindow;

// Inserts a window at some position in the list.
//
// Called by AppleScript which takes care of bounds checking; caller must do so
// otherwise.
- (void)insertInAppleScriptWindows:(WindowAppleScript*)aWindow
                           atIndex:(int)index;

// Removes a window from the list.
//
// Called by AppleScript which takes care of bounds checking; caller must do so
// otherwise.
- (void)removeFromAppleScriptWindowsAtIndex:(int)index;

// ----- Bookmarks -----

@end

#endif  // CHROME_BROWSER_UI_COCOA_APPLESCRIPT_BROWSERCRAPPLICATION_APPLESCRIPT_H_
