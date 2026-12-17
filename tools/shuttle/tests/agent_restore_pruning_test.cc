// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Tests the production container pruning used before context creation. Small
// value types keep this runnable without Chromium's pruned test targets.
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

#include "components/sessions/core/tab_restore_pruning.h"

namespace {
struct Tab {
  int id;
  std::optional<int> group;
  std::optional<int> split_id;
  std::optional<int> split_visual_data = 1;
};
struct Container {
  int id;
  int original_id;
};
using Tabs = std::vector<std::unique_ptr<Tab>>;
using Containers = std::map<int, std::unique_ptr<Container>>;
}  // namespace

int main() {
  int checks = 0;
  int failures = 0;
  auto expect = [&checks, &failures](bool actual, const char* name) {
    ++checks;
    if (!actual) {
      ++failures;
      std::fprintf(stderr, "FAIL: %s\n", name);
    }
  };
  Tab standalone{42, 7, 8};
  sessions::MakeRestoredTabStandalone(standalone);
  expect(!standalone.split_id && !standalone.split_visual_data &&
             standalone.group == 7,
         "top-level split survivor loses split metadata but keeps identity "
         "grouping");
  Tabs tabs;
  tabs.push_back(std::make_unique<Tab>(Tab{1, 7, 8}));
  tabs.push_back(std::make_unique<Tab>(Tab{2, 7, 8}));
  tabs.push_back(std::make_unique<Tab>(Tab{3, 9, std::nullopt}));
  Containers splits;
  splits[8] = std::make_unique<Container>(Container{500, 501});
  auto result = sessions::NormalizeRestoreSplits(tabs, splits, 500);
  expect(!result.rejected_request && !result.surviving_requested_tab,
         "an intact requested split needs no redirect");
  expect(splits.size() == 1 && tabs[0]->split_id == 8 && tabs[1]->split_id == 8,
         "both surviving halves retain their split");

  // A mixed window/group after one identity is rejected must not reconstruct
  // a one-tab split or crash in ReconstructSplits.
  tabs.erase(tabs.begin() + 1);
  result = sessions::NormalizeRestoreSplits(tabs, splits, 500);
  expect(!result.rejected_request && result.surviving_requested_tab == 1,
         "requesting a partial split redirects to its surviving tab");
  expect(!tabs[0]->split_id && !tabs[0]->split_visual_data,
         "partial split loses both split id and visuals");
  expect(splits.empty(), "partial split metadata is removed");
  expect(tabs[0]->group == 7, "split repair preserves agent grouping");
  expect(tabs.size() == 2 && tabs[1]->id == 3 && tabs[1]->group == 9,
         "partial split repair preserves an unrelated outer-window identity");

  // The requested nested split is empty while an unrelated outer tab remains.
  // This rejection is checked before the caller creates/shows/closes context.
  tabs.clear();
  tabs.push_back(std::make_unique<Tab>(Tab{3, 9, std::nullopt}));
  splits[8] = std::make_unique<Container>(Container{500, 501});
  result = sessions::NormalizeRestoreSplits(tabs, splits, 500);
  expect(result.rejected_request && !result.surviving_requested_tab,
         "empty nested split rejects its requested id");
  expect(splits.empty() && tabs.size() == 1 && tabs[0]->id == 3,
         "empty nested split metadata is removed without touching outer tab");
  splits[8] = std::make_unique<Container>(Container{500, 501});
  result = sessions::NormalizeRestoreSplits(tabs, splits, 501);
  expect(result.rejected_request, "empty split also rejects its original id");

  Containers groups;
  groups[7] = std::make_unique<Container>(Container{700, 701});
  groups[9] = std::make_unique<Container>(Container{900, 901});
  expect(sessions::PruneEmptyRestoreGroups(tabs, groups, 700),
         "empty nested agent group rejects its requested id");
  expect(groups.size() == 1 && groups.contains(9),
         "empty group metadata is removed while surviving group remains");
  groups[7] = std::make_unique<Container>(Container{700, 701});
  expect(sessions::PruneEmptyRestoreGroups(tabs, groups, 701),
         "empty nested group also rejects its original id");
  expect(!sessions::PruneEmptyRestoreGroups(tabs, groups, 900),
         "the surviving requested group is restorable");

  // Corrupt/legacy split cardinality is normalized instead of reaching a CHECK.
  tabs.clear();
  for (int id : {1, 2, 3}) {
    tabs.push_back(std::make_unique<Tab>(Tab{id, 7, 8}));
  }
  splits[8] = std::make_unique<Container>(Container{500, 501});
  sessions::NormalizeRestoreSplits(tabs, splits, 0);
  expect(splits.empty() && std::ranges::all_of(tabs,
                                               [](const auto& tab) {
                                                 return !tab->split_id &&
                                                        !tab->split_visual_data;
                                               }),
         "unsupported split cardinality becomes standalone surviving tabs");

  std::printf("%s: %d restore pruning checks\n", failures ? "FAIL" : "PASS",
              checks);
  return failures ? 1 : 0;
}
