// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_SESSIONS_CORE_TAB_RESTORE_PRUNING_H_
#define COMPONENTS_SESSIONS_CORE_TAB_RESTORE_PRUNING_H_

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>

namespace sessions {

template <typename Id>
struct RestoreSplitPruningResult {
  bool rejected_request = false;
  std::optional<Id> surviving_requested_tab;
};

template <typename Tab>
void MakeRestoredTabStandalone(Tab& tab) {
  tab.split_id.reset();
  tab.split_visual_data.reset();
}

// Identity pruning can leave one half of a split. Preserve that page as a
// standalone tab, redirect an explicit request for the old split to it, and
// reject an empty requested split before any context is created/shown/closed.
// Container metadata is removed before reconstruction.
template <typename Tabs, typename Splits, typename Id>
RestoreSplitPruningResult<Id> NormalizeRestoreSplits(Tabs& tabs,
                                                     Splits& splits,
                                                     Id requested_id) {
  RestoreSplitPruningResult<Id> result;
  std::map<typename Splits::key_type, std::size_t> counts;
  for (const auto& tab : tabs) {
    if (tab->split_id) {
      ++counts[*tab->split_id];
    }
  }
  for (const auto& [split_id, split] : splits) {
    if (split->id != requested_id && split->original_id != requested_id) {
      continue;
    }
    result.rejected_request = counts[split_id] == 0 || counts[split_id] > 2;
    if (counts[split_id] == 1) {
      const auto survivor =
          std::ranges::find_if(tabs, [&split_id](const auto& tab) {
            return tab->split_id && *tab->split_id == split_id;
          });
      result.surviving_requested_tab = (*survivor)->id;
    }
  }
  for (const auto& tab : tabs) {
    if (tab->split_id && counts[*tab->split_id] != 2) {
      MakeRestoredTabStandalone(*tab);
    }
  }
  std::erase_if(splits, [&counts](const auto& split) {
    return counts[split.first] != 2;
  });
  return result;
}

// Return whether the requested group became empty while removing all obsolete
// group metadata. The caller must stop before mutating a restoration context.
template <typename Tabs, typename Groups, typename Id>
bool PruneEmptyRestoreGroups(const Tabs& tabs,
                             Groups& groups,
                             Id requested_id) {
  bool rejected_request = false;
  std::erase_if(groups, [&tabs, requested_id,
                         &rejected_request](const auto& group) {
    const bool empty = std::ranges::none_of(tabs, [&group](const auto& tab) {
      return tab->group && *tab->group == group.first;
    });
    if (empty && (group.second->id == requested_id ||
                  group.second->original_id == requested_id)) {
      rejected_request = true;
    }
    return empty;
  });
  return rejected_request;
}

}  // namespace sessions

#endif  // COMPONENTS_SESSIONS_CORE_TAB_RESTORE_PRUNING_H_
