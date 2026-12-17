// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/profile_registry.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <optional>
#include <utility>

#include "base/containers/fixed_flat_set.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/hash/hash.h"
#include "base/json/values_util.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/shuttle/agent_partition.h"
#include "chrome/browser/shuttle/pref_names.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/chrome_paths_internal.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/storage_partition.h"
#include "services/network/public/mojom/cookie_manager.mojom.h"

namespace shuttle {

namespace {

constexpr size_t kMaxIdLength = 64;
constexpr size_t kMaxNameLength = 64;  // UTF-16 code units.
// Avatars live in prefs; keep data: URLs small (a 256x256 PNG or JPEG fits).
constexpr size_t kMaxAvatarLength = 256 * 1024;

constexpr char kName[] = "name";
constexpr char kColor[] = "color";
constexpr char kAvatar[] = "avatar";
constexpr char kCreated[] = "created";
constexpr char kLastActive[] = "last_active";
constexpr char kKeep[] = "keep";

// Indexed by TabGroupColorId.
constexpr std::array<std::string_view, 9> kColorNames = {
    "grey", "blue", "red", "yellow", "green", "pink", "purple", "cyan", "orange",
};
static_assert(kColorNames.size() ==
              static_cast<size_t>(tab_groups::TabGroupColorId::kNumEntries));

// Colors for agents without a chosen one (no grey: it reads as "no agent").
tab_groups::TabGroupColorId DefaultColor(const std::string& id) {
  static constexpr std::array kColors = {
      tab_groups::TabGroupColorId::kBlue,   tab_groups::TabGroupColorId::kRed,
      tab_groups::TabGroupColorId::kYellow, tab_groups::TabGroupColorId::kGreen,
      tab_groups::TabGroupColorId::kPink,   tab_groups::TabGroupColorId::kPurple,
      tab_groups::TabGroupColorId::kCyan,   tab_groups::TabGroupColorId::kOrange,
  };
  return kColors[base::PersistentHash(id) % kColors.size()];
}

void ApplyIdentity(base::DictValue& dict,
                   const ProfileRegistry::Identity& identity) {
  if (identity.name) {
    dict.Set(kName, *identity.name);
  }
  if (identity.color) {
    dict.Set(kColor, static_cast<int>(*identity.color));
  }
  if (identity.avatar) {
    if (identity.avatar->empty()) {
      dict.Remove(kAvatar);
    } else {
      dict.Set(kAvatar, *identity.avatar);
    }
  }
  if (identity.keep) {
    // Stored only when on.
    if (*identity.keep) {
      dict.Set(kKeep, true);
    } else {
      dict.Remove(kKeep);
    }
  }
  if (identity.persist_session_cookies) {
    // Stored only when off; missing = on.
    if (*identity.persist_session_cookies) {
      dict.Remove(prefs::kPersistSessionCookies);
    } else {
      dict.Set(prefs::kPersistSessionCookies, false);
    }
  }
}

std::string DomainFor(std::string_view id) {
  return base::StrCat({kAgentPartitionDomainPrefix, id});
}

// Opens directory `name` in `parent_fd` without following a link; it must be
// owned by this user. Never creates it.
base::ScopedFD OpenOwnDir(int parent_fd, const char* name) {
  base::ScopedFD fd(HANDLE_EINTR(openat(
      parent_fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat st;
  if (!fd.is_valid() || fstat(fd.get(), &st) != 0 || st.st_uid != geteuid()) {
    return base::ScopedFD();
  }
  return fd;
}

// Opens <profile>/<first>/<second> (each owned by this user, no link
// followed below the profile directory).
base::ScopedFD OpenProfileSubdir(const base::FilePath& profile_path,
                                 const char* first,
                                 const char* second) {
  base::ScopedFD profile_fd(HANDLE_EINTR(
      open(profile_path.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!profile_fd.is_valid()) {
    return base::ScopedFD();
  }
  base::ScopedFD first_fd = OpenOwnDir(profile_fd.get(), first);
  if (!first_fd.is_valid()) {
    return base::ScopedFD();
  }
  return OpenOwnDir(first_fd.get(), second);
}

// The entry names in directory `dir_fd` (without "." and ".."), or nullopt
// if the directory couldn't be read completely.
std::optional<std::vector<std::string>> ListDirChecked(int dir_fd) {
  std::vector<std::string> names;
  // fdopendir takes over the fd it is given.
  int list_fd = HANDLE_EINTR(dup(dir_fd));
  DIR* dir = list_fd >= 0 ? fdopendir(list_fd) : nullptr;
  if (!dir) {
    if (list_fd >= 0) {
      close(list_fd);
    }
    return std::nullopt;
  }
  bool ok = true;
  while (true) {
    errno = 0;
    dirent* entry = readdir(dir);
    if (!entry) {
      ok = errno == 0;
      break;
    }
    std::string_view name(entry->d_name);
    if (name != "." && name != "..") {
      names.emplace_back(name);
    }
  }
  closedir(dir);
  if (!ok) {
    return std::nullopt;
  }
  return names;
}

// ListDirChecked, best effort: what could be read.
std::vector<std::string> ListDir(int dir_fd) {
  return ListDirChecked(dir_fd).value_or(std::vector<std::string>());
}

// Removes `name` in `parent_fd` and everything below it, relative to opened
// directories only: a link is removed as a link, never followed; directories
// not owned by this user, or deeper than `depth` levels, are kept (and so are
// their parents then).
void DeleteTreeAt(int parent_fd, const std::string& name, int depth) {
  struct stat st;
  if (fstatat(parent_fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
    return;
  }
  if (!S_ISDIR(st.st_mode)) {
    // Fails (and keeps it) if it was swapped for a directory meanwhile.
    unlinkat(parent_fd, name.c_str(), 0);
    return;
  }
  if (depth <= 0) {
    return;
  }
  base::ScopedFD dir_fd = OpenOwnDir(parent_fd, name.c_str());
  if (!dir_fd.is_valid()) {
    return;
  }
  for (const std::string& child : ListDir(dir_fd.get())) {
    DeleteTreeAt(dir_fd.get(), child, depth - 1);
  }
  unlinkat(parent_fd, name.c_str(), AT_REMOVEDIR);
}

// Removes <profile>/shuttle/secrets/<id> for each id `matches` accepts:
// the files in it, then the directory. Nothing is followed through a link
// (an entry that is a link is removed as a link); subdirectories (never
// created by save-text) are left alone, and so is their parent then.
void DeleteSecretDirs(base::FilePath profile_path,
                      base::RepeatingCallback<bool(std::string_view)> matches) {
  base::ScopedFD secrets_fd =
      OpenProfileSubdir(profile_path, "shuttle", "secrets");
  if (!secrets_fd.is_valid()) {
    return;
  }
  for (const std::string& id : ListDir(secrets_fd.get())) {
    if (!matches.Run(id)) {
      continue;
    }
    base::ScopedFD agent_fd = OpenOwnDir(secrets_fd.get(), id.c_str());
    if (!agent_fd.is_valid()) {
      // A link (or not ours): remove the link itself, never its target.
      struct stat st;
      if (fstatat(secrets_fd.get(), id.c_str(), &st, AT_SYMLINK_NOFOLLOW) ==
              0 &&
          S_ISLNK(st.st_mode)) {
        unlinkat(secrets_fd.get(), id.c_str(), 0);
      }
      continue;
    }
    for (const std::string& file : ListDir(agent_fd.get())) {
      // Fails (and keeps) a subdirectory: unlinkat without AT_REMOVEDIR.
      unlinkat(agent_fd.get(), file.c_str(), 0);
    }
    unlinkat(secrets_fd.get(), id.c_str(), AT_REMOVEDIR);
  }
}

// Removes the on-disk directories of throwaway agents' (in-memory) storage
// partitions that `matches` accepts: <profile>/Storage/ext/shuttle-tmp-<id>.
// Chromium still keeps the GPU shader caches of in-memory partitions there;
// nothing else is written. Anchored like DeleteSecretDirs: a linked Storage,
// ext or partition directory is never followed.
void DeleteThrowawayPartitionDirs(
    base::FilePath profile_path,
    base::RepeatingCallback<bool(std::string_view)> matches) {
  // The deepest GPU cache file is <id>/def/<cache>/<subdir>/<file>.
  constexpr int kMaxDepth = 8;
  const std::string prefix =
      std::string(kAgentPartitionDomainPrefix) + kThrowawayAgentIdPrefix;
  base::ScopedFD ext_fd = OpenProfileSubdir(profile_path, "Storage", "ext");
  if (!ext_fd.is_valid()) {
    return;
  }
  for (const std::string& name : ListDir(ext_fd.get())) {
    if (base::StartsWith(name, prefix) &&
        matches.Run(std::string_view(name).substr(
            sizeof(kAgentPartitionDomainPrefix) - 1))) {
      DeleteTreeAt(ext_fd.get(), name, kMaxDepth);
    }
  }
}

// Both of the above, for one predicate.
void DeleteThrowawayFiles(
    base::FilePath profile_path,
    base::RepeatingCallback<bool(std::string_view)> matches) {
  DeleteSecretDirs(profile_path, matches);
  DeleteThrowawayPartitionDirs(profile_path, matches);
}

// Agent partitions' caches (HTTP cache, code cache) live in a tree parallel
// to the profile directory on macOS and Linux (chrome::GetUserCacheDirectory:
// ~/Library/Caches, ~/.cache): <cache root>/Storage/ext/shuttle-<id>/def.
// Profile::AsyncObliterateStoragePartition never touches that tree, so a
// deleted agent's caches would stay on disk for good. They are removed in two
// steps: renamed to <ext>/.shuttle-trash-<16 hex> on the registry's file
// sequence (one rename: quick, so creation and shutdown never wait for a
// large tree), then deleted on a best-effort sequence that shutdown abandons
// (the next start finishes it). Everything fails closed: whatever can't be
// read, or isn't clearly an agent cache of this profile, is left alone.

constexpr char kCacheTrashPrefix[] = ".shuttle-trash-";
constexpr size_t kCacheTrashHexLength = 16;
// Marker in <cache root>/Storage/ext naming the profile that owns the tree.
constexpr char kCacheOwnerMarker[] = ".shuttle-profile";
// Set by a second profile that finds the tree owned by another: the tree is
// shared (Linux profiles with different XDG_CONFIG_HOME, one XDG_CACHE_HOME),
// and neither profile cleans it from then on.
constexpr char kCacheSharedMarker[] = ".shuttle-shared";
// The only entries a partition's cache directory may hold (in def/).
constexpr auto kCacheEntries = base::MakeFixedFlatSet<std::string_view>(
    {"Cache", "Code Cache", "GPUCache", "GrShaderCache", "GraphiteDawnCache",
     "DawnGraphiteCache", "DawnWebGPUCache", "ShaderCache"});

bool IsCacheTrashName(std::string_view name) {
  if (!base::StartsWith(name, kCacheTrashPrefix)) {
    return false;
  }
  std::string_view hex = name.substr(sizeof(kCacheTrashPrefix) - 1);
  return hex.size() == kCacheTrashHexLength &&
         std::ranges::all_of(hex, [](char c) {
           return base::IsAsciiDigit(c) || (c >= 'a' && c <= 'f');
         });
}

// Whether `name` in `parent_fd` is a directory (no link) owned by this user
// that holds at most def/, and def/ only cache entries. False whenever
// anything can't be opened or read completely.
bool IsCacheOnlyDir(int parent_fd, const std::string& name) {
  base::ScopedFD partition_fd = OpenOwnDir(parent_fd, name.c_str());
  if (!partition_fd.is_valid()) {
    return false;
  }
  std::optional<std::vector<std::string>> entries =
      ListDirChecked(partition_fd.get());
  if (!entries) {
    return false;
  }
  for (const std::string& entry : *entries) {
    if (entry != "def") {
      return false;
    }
    base::ScopedFD def_fd = OpenOwnDir(partition_fd.get(), "def");
    if (!def_fd.is_valid()) {
      return false;
    }
    std::optional<std::vector<std::string>> caches =
        ListDirChecked(def_fd.get());
    if (!caches) {
      return false;
    }
    for (const std::string& cache : *caches) {
      if (!kCacheEntries.contains(cache)) {
        return false;
      }
    }
  }
  return true;
}

// Opens the regular file `name` in `dir_fd` without following a link or
// blocking (a FIFO or device fails).
base::ScopedFD OpenRegularFile(int dir_fd, const char* name) {
  base::ScopedFD fd(HANDLE_EINTR(openat(
      dir_fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  struct stat st;
  if (!fd.is_valid() || fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
    return base::ScopedFD();
  }
  return fd;
}

// OpenOwnDir, creating the directory (0700) first if it is missing.
base::ScopedFD OpenOrCreateOwnDir(int parent_fd, const char* name) {
  if (mkdirat(parent_fd, name, 0700) != 0 && errno != EEXIST) {
    return base::ScopedFD();
  }
  return OpenOwnDir(parent_fd, name);
}

// Opens <cache root>/Storage/ext if this profile alone owns it, else invalid.
// Missing directories are created, so the marker is in place before Chromium
// first writes a cache there (an unmarked tree could be claimed by another
// profile later).
// The cache root and the profile directory end in the same relative path
// (<product>/<profile>); the part before it is the platform cache base, and
// from there on no link is followed. Owned: it isn't the profile's own
// Storage/ext, it isn't marked shared, and its owner marker names
// `profile_path` (claimed if missing: the first start with this code). A
// marker naming another profile marks the tree shared.
base::ScopedFD OpenOwnedCacheExt(const base::FilePath& cache_root,
                                 const base::FilePath& profile_path) {
  const std::vector<base::FilePath::StringType> cache_parts =
      cache_root.GetComponents();
  const std::vector<base::FilePath::StringType> profile_parts =
      profile_path.GetComponents();
  size_t common = 0;
  while (common < cache_parts.size() && common < profile_parts.size() &&
         cache_parts[cache_parts.size() - 1 - common] ==
             profile_parts[profile_parts.size() - 1 - common]) {
    ++common;
  }
  if (common == 0 || common == cache_parts.size()) {
    return base::ScopedFD();
  }
  base::FilePath base_path(cache_parts[0]);
  for (size_t i = 1; i < cache_parts.size() - common; ++i) {
    base_path = base_path.Append(cache_parts[i]);
  }
  base::ScopedFD dir_fd(HANDLE_EINTR(
      open(base_path.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  for (size_t i = cache_parts.size() - common;
       dir_fd.is_valid() && i < cache_parts.size(); ++i) {
    dir_fd = OpenOrCreateOwnDir(dir_fd.get(), cache_parts[i].c_str());
  }
  if (dir_fd.is_valid()) {
    dir_fd = OpenOrCreateOwnDir(dir_fd.get(), "Storage");
  }
  base::ScopedFD ext_fd = dir_fd.is_valid()
                              ? OpenOrCreateOwnDir(dir_fd.get(), "ext")
                              : base::ScopedFD();
  struct stat ext_st;
  if (!ext_fd.is_valid() || fstat(ext_fd.get(), &ext_st) != 0) {
    return base::ScopedFD();
  }
  if (base::ScopedFD profile_ext =
          OpenProfileSubdir(profile_path, "Storage", "ext");
      profile_ext.is_valid()) {
    struct stat profile_st;
    if (fstat(profile_ext.get(), &profile_st) != 0 ||
        (profile_st.st_dev == ext_st.st_dev &&
         profile_st.st_ino == ext_st.st_ino)) {
      return base::ScopedFD();
    }
  }
  struct stat st;
  if (fstatat(ext_fd.get(), kCacheSharedMarker, &st, AT_SYMLINK_NOFOLLOW) ==
          0 ||
      errno != ENOENT) {
    return base::ScopedFD();
  }
  const std::string& owner = profile_path.value();
  if (fstatat(ext_fd.get(), kCacheOwnerMarker, &st, AT_SYMLINK_NOFOLLOW) ==
      0) {
    base::ScopedFD marker = OpenRegularFile(ext_fd.get(), kCacheOwnerMarker);
    std::string content(owner.size() + 1, '\0');
    ssize_t n = marker.is_valid() ? HANDLE_EINTR(read(
                                        marker.get(), content.data(),
                                        content.size()))
                                  : -1;
    if (n == static_cast<ssize_t>(owner.size()) &&
        content.compare(0, owner.size(), owner) == 0) {
      return ext_fd;
    }
    LOG(WARNING) << "Shuttle: agent cache tree in " << cache_root
                 << " is shared with another profile; not cleaned";
    base::ScopedFD shared(HANDLE_EINTR(openat(
        ext_fd.get(), kCacheSharedMarker,
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC,
        0600)));
    return base::ScopedFD();
  }
  if (errno != ENOENT) {
    return base::ScopedFD();
  }
  base::ScopedFD created(HANDLE_EINTR(openat(
      ext_fd.get(), kCacheOwnerMarker,
      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC,
      0600)));
  if (!created.is_valid()) {
    if (errno == EEXIST) {
      // Another profile claimed it just now: the tree is shared.
      base::ScopedFD shared(HANDLE_EINTR(openat(
          ext_fd.get(), kCacheSharedMarker,
          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC,
          0600)));
    }
    return base::ScopedFD();
  }
  if (!base::WriteFileDescriptor(created.get(), owner)) {
    return base::ScopedFD();
  }
  return ext_fd;
}

// Moves the cache directories of the agent ids `matches` accepts to the
// trash. Only canonical ids (a case-variant name could alias a live agent's
// directory on a case-insensitive volume); a link is removed as a link;
// anything else that isn't IsCacheOnlyDir is kept.
void TrashPartitionCacheDirs(
    base::FilePath cache_root,
    base::FilePath profile_path,
    base::RepeatingCallback<bool(std::string_view)> matches) {
  if (cache_root.empty()) {
    return;
  }
  base::ScopedFD ext_fd = OpenOwnedCacheExt(cache_root, profile_path);
  if (!ext_fd.is_valid()) {
    return;
  }
  for (const std::string& name : ListDir(ext_fd.get())) {
    if (!base::StartsWith(name, kAgentPartitionDomainPrefix)) {
      continue;
    }
    std::string_view id =
        std::string_view(name).substr(sizeof(kAgentPartitionDomainPrefix) - 1);
    if (!ProfileRegistry::IsValidId(id) || !matches.Run(id)) {
      continue;
    }
    struct stat st;
    if (fstatat(ext_fd.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
      continue;
    }
    if (S_ISLNK(st.st_mode)) {
      unlinkat(ext_fd.get(), name.c_str(), 0);
      continue;
    }
    if (!IsCacheOnlyDir(ext_fd.get(), name)) {
      LOG(WARNING) << "Shuttle: " << name
                   << " in the cache tree isn't only caches; kept";
      continue;
    }
    const std::string trash =
        kCacheTrashPrefix +
        base::HexEncodeLower(base::RandBytesAsVector(kCacheTrashHexLength / 2));
    renameat(ext_fd.get(), name.c_str(), ext_fd.get(), trash.c_str());
  }
}

// Deletes the trash of TrashPartitionCacheDirs (exact trash names whose
// content is still only caches).
void EmptyCacheTrash(base::FilePath cache_root, base::FilePath profile_path) {
  // The deepest cache file is <trash>/def/Code Cache/<kind>/index-dir/<file>.
  constexpr int kMaxDepth = 8;
  if (cache_root.empty()) {
    return;
  }
  base::ScopedFD ext_fd = OpenOwnedCacheExt(cache_root, profile_path);
  if (!ext_fd.is_valid()) {
    return;
  }
  for (const std::string& name : ListDir(ext_fd.get())) {
    if (IsCacheTrashName(name) && IsCacheOnlyDir(ext_fd.get(), name)) {
      DeleteTreeAt(ext_fd.get(), name, kMaxDepth);
    }
  }
}

// The profile's cache root if it is separate from the profile directory,
// else empty.
base::FilePath SeparateCacheRoot(const base::FilePath& profile_path) {
  base::FilePath cache_root;
  chrome::GetUserCacheDirectory(profile_path, &cache_root);
  return cache_root == profile_path ? base::FilePath() : cache_root;
}

// Startup cleanup: a previous run's throwaway files, and the cache
// directories of every agent that no longer exists (moved to the trash).
void CleanUpStaleFiles(
    base::FilePath profile_path,
    base::FilePath cache_root,
    base::RepeatingCallback<bool(std::string_view)> stale_throwaway,
    base::RepeatingCallback<bool(std::string_view)> stale_agent) {
  DeleteThrowawayFiles(profile_path, stale_throwaway);
  TrashPartitionCacheDirs(cache_root, profile_path, stale_agent);
}

void FlushPartition(content::StoragePartition* partition) {
  partition->GetCookieManagerForBrowserProcess()->FlushCookieStore(
      base::DoNothing());
}

}  // namespace

ProfileRegistry::Entry::Entry() = default;
ProfileRegistry::Entry::Entry(const Entry&) = default;
ProfileRegistry::Entry::~Entry() = default;
ProfileRegistry::Identity::Identity() = default;
ProfileRegistry::Identity::Identity(const Identity&) = default;
ProfileRegistry::Identity::~Identity() = default;

ProfileRegistry::ProfileRegistry(Profile* profile)
    : profile_(profile),
      cache_root_(SeparateCacheRoot(profile->GetPath())),
      file_task_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})),
      cache_trash_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {
  // Agents from before activity was recorded start their idle clock now, so
  // a cleanup by age can't sweep an agent that was in use yesterday.
  {
    std::vector<std::string> unstamped;
    for (auto [id, value] : profile_->GetPrefs()->GetDict(prefs::kProfiles)) {
      const base::DictValue* dict = value.GetIfDict();
      if (!dict || !dict->Find(kLastActive)) {
        unstamped.push_back(id);
      }
    }
    if (!unstamped.empty()) {
      ScopedDictPrefUpdate update(profile_->GetPrefs(), prefs::kProfiles);
      for (const std::string& id : unstamped) {
        update->EnsureDict(id)->Set(kLastActive,
                                    base::TimeToValue(base::Time::Now()));
      }
    }
  }
  // Profiles deleted while their partition was loaded: their directories can
  // be removed now, before any agent tab loads them again. Each id stays
  // reserved (IsDeleting) until that is done.
  const base::ListValue& pending =
      profile_->GetPrefs()->GetList(prefs::kPendingDeletes);
  std::set<std::string> ids;
  for (const base::Value& value : pending) {
    if (value.is_string() && !Exists(value.GetString())) {
      ids.insert(value.GetString());
    }
  }
  for (const std::string& id : ids) {
    Obliterate(id, base::DoNothing());
  }
  // Throwaway agents never outlive the browser; their save-text files and
  // GPU caches left by a crash go now. Persistent agents with a "tmp-" id
  // (created before the prefix was reserved) keep theirs. Every agent that
  // no longer exists loses its cache directory (moved to the trash, emptied
  // in the background): one deleted in an earlier version, or while its
  // partition was loaded (the network service kept writing to it). No agent
  // is created until this is done (StartupCleanupDone), so it can't hit a
  // live one's files.
  std::set<std::string> persistent;
  for (auto [id, value] : profile_->GetPrefs()->GetDict(prefs::kProfiles)) {
    persistent.insert(id);
  }
  auto stale_throwaway = base::BindRepeating(
      [](const std::set<std::string>& persistent, std::string_view name) {
        return ProfileRegistry::IsThrowawayId(name) &&
               !persistent.contains(std::string(name));
      },
      persistent);
  auto stale_agent = base::BindRepeating(
      [](const std::set<std::string>& persistent, std::string_view name) {
        return !persistent.contains(std::string(name));
      },
      std::move(persistent));
  file_task_runner_->PostTaskAndReply(
      FROM_HERE,
      base::BindOnce(&CleanUpStaleFiles, profile_->GetPath(), cache_root_,
                     std::move(stale_throwaway), std::move(stale_agent)),
      base::BindOnce(
          [](base::WeakPtr<ProfileRegistry> self) {
            if (self) {
              self->startup_cleanup_done_ = true;
              self->EmptyCacheTrashLater();
              auto callbacks = std::move(self->startup_callbacks_);
              for (auto& done : callbacks) {
                std::move(done).Run();
              }
            }
          },
          weak_factory_.GetWeakPtr()));
}

ProfileRegistry::~ProfileRegistry() = default;

void ProfileRegistry::WhenStartupCleanupDone(base::OnceClosure done) {
  if (startup_cleanup_done_) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                             std::move(done));
  } else {
    startup_callbacks_.push_back(std::move(done));
  }
}

// static
void ProfileRegistry::RegisterProfilePrefs(
    user_prefs::PrefRegistrySyncable* registry) {
  registry->RegisterDictionaryPref(prefs::kProfiles);
  registry->RegisterListPref(prefs::kPendingDeletes);
}

// static
bool ProfileRegistry::IsValidId(std::string_view id) {
  if (id.empty() || id.size() > kMaxIdLength || id.front() == '-' ||
      id.back() == '-') {
    return false;
  }
  char previous = 0;
  for (char c : id) {
    bool ok = base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '-';
    if (!ok || (c == '-' && previous == '-')) {
      return false;
    }
    previous = c;
  }
  return true;
}

// static
bool ProfileRegistry::IsThrowawayId(std::string_view id) {
  return base::StartsWith(id, kThrowawayPrefix);
}

// static
std::string ProfileRegistry::IdForConfig(
    const content::StoragePartitionConfig& config) {
  const std::string& domain = config.partition_domain();
  if (config.is_default() || !config.partition_name().empty() ||
      !base::StartsWith(domain, kAgentPartitionDomainPrefix)) {
    return std::string();
  }
  std::string id = domain.substr(sizeof(kAgentPartitionDomainPrefix) - 1);
  // Only throwaway agents have in-memory storage. On-disk "tmp-" partitions
  // are persistent agents created before the prefix was reserved.
  if (!IsValidId(id) || (config.in_memory() && !IsThrowawayId(id))) {
    return std::string();
  }
  return id;
}

// static
std::string ProfileRegistry::CheckName(std::string_view name) {
  std::u16string name16 = base::UTF8ToUTF16(name);
  if (base::TrimWhitespace(name16, base::TRIM_ALL).empty()) {
    return "The name must not be empty";
  }
  if (name16.size() > kMaxNameLength) {
    return "The name is too long (max 64 characters)";
  }
  return std::string();
}

// static
std::string ProfileRegistry::CheckAvatar(std::string_view avatar) {
  if (avatar.empty()) {
    return std::string();
  }
  if (avatar.size() > kMaxAvatarLength) {
    return "The avatar is too large (max 256 KB)";
  }
  if (!base::StartsWith(avatar, "https://") &&
      !base::StartsWith(avatar, "data:image/")) {
    return "The avatar must be an https: or data:image/ URL";
  }
  return std::string();
}

// static
std::string_view ProfileRegistry::ColorName(
    tab_groups::TabGroupColorId color) {
  size_t index = static_cast<size_t>(color);
  return index < kColorNames.size() ? kColorNames[index] : kColorNames[0];
}

// static
std::optional<tab_groups::TabGroupColorId> ProfileRegistry::ColorFromName(
    std::string_view name) {
  for (size_t i = 0; i < kColorNames.size(); ++i) {
    if (kColorNames[i] == name) {
      return static_cast<tab_groups::TabGroupColorId>(i);
    }
  }
  return std::nullopt;
}

bool ProfileRegistry::Exists(const std::string& id) const {
  return throwaway_.contains(id) ||
         profile_->GetPrefs()->GetDict(prefs::kProfiles).contains(id);
}

std::optional<ProfileRegistry::Entry> ProfileRegistry::Get(
    const std::string& id) const {
  if (auto it = throwaway_.find(id); it != throwaway_.end()) {
    return it->second.entry;
  }
  const base::Value* value =
      profile_->GetPrefs()->GetDict(prefs::kProfiles).Find(id);
  if (!value) {
    return std::nullopt;
  }
  Entry entry;
  entry.id = id;
  entry.name = id;
  entry.color = DefaultColor(id);
  if (const base::DictValue* dict = value->GetIfDict()) {
    if (const base::Value* created = dict->Find(kCreated)) {
      entry.created = base::ValueToTime(*created).value_or(base::Time());
    }
    if (const std::string* name = dict->FindString(kName);
        name && !name->empty()) {
      entry.name = *name;
    }
    if (std::optional<int> color = dict->FindInt(kColor);
        color && *color >= 0 &&
        *color < static_cast<int>(tab_groups::TabGroupColorId::kNumEntries)) {
      entry.color = static_cast<tab_groups::TabGroupColorId>(*color);
    }
    if (const std::string* avatar = dict->FindString(kAvatar)) {
      entry.avatar = *avatar;
    }
    entry.persist_session_cookies =
        dict->FindBool(prefs::kPersistSessionCookies).value_or(true);
    if (const base::Value* last_active = dict->Find(kLastActive)) {
      entry.last_active =
          base::ValueToTime(*last_active).value_or(base::Time());
    }
    entry.keep = dict->FindBool(kKeep).value_or(false);
  }
  return entry;
}

std::vector<ProfileRegistry::Entry> ProfileRegistry::List() const {
  std::vector<Entry> entries;
  for (auto [id, value] : profile_->GetPrefs()->GetDict(prefs::kProfiles)) {
    if (std::optional<Entry> entry = Get(id)) {
      entries.push_back(std::move(*entry));
    }
  }
  for (const auto& [id, throwaway] : throwaway_) {
    entries.push_back(throwaway.entry);
  }
  return entries;
}

bool ProfileRegistry::Create(const std::string& id, const Identity& identity) {
  DCHECK(IsValidId(id));
  DCHECK(!IsThrowawayId(id));
  CHECK(startup_cleanup_done_);
  if (Exists(id) || IsDeleting(id)) {
    return false;
  }
  base::DictValue dict;
  dict.Set(kCreated, base::TimeToValue(base::Time::Now()));
  ApplyIdentity(dict, identity);
  ScopedDictPrefUpdate update(profile_->GetPrefs(), prefs::kProfiles);
  update->Set(id, std::move(dict));
  // A re-created profile must not be wiped at the next launch.
  SetPendingDelete(id, false);
  gc_required_.erase(id);
  return true;
}

std::string ProfileRegistry::CreateThrowaway(const Identity& identity) {
  DCHECK(!identity.avatar && !identity.persist_session_cookies);
  CHECK(startup_cleanup_done_);
  std::string id;
  do {
    id = kThrowawayPrefix + base::HexEncodeLower(base::RandBytesAsVector(6));
  } while (Exists(id) || used_throwaway_ids_.contains(id));
  used_throwaway_ids_.insert(id);
  Throwaway& throwaway = throwaway_[id];
  throwaway.entry.id = id;
  throwaway.entry.name = identity.name.value_or(id);
  throwaway.entry.color = identity.color.value_or(DefaultColor(id));
  throwaway.entry.created = base::Time::Now();
  throwaway.entry.persist_session_cookies = false;
  throwaway.entry.throwaway = true;
  throwaway.entry.idle_timeout =
      identity.idle_timeout.value_or(kDefaultThrowawayIdleTimeout);
  throwaway.last_active = base::TimeTicks::Now();
  return id;
}

bool ProfileRegistry::IsThrowaway(const std::string& id) const {
  return throwaway_.contains(id);
}

std::vector<std::string> ProfileRegistry::ThrowawayIds() const {
  std::vector<std::string> ids;
  for (const auto& [id, throwaway] : throwaway_) {
    ids.push_back(id);
  }
  return ids;
}

void ProfileRegistry::RecordActivity(const std::string& id,
                                     base::Time when,
                                     bool throttle) {
  if (throwaway_.contains(id) || !Exists(id)) {
    return;
  }
  const base::DictValue* dict =
      profile_->GetPrefs()->GetDict(prefs::kProfiles).FindDict(id);
  const base::Value* stored = dict ? dict->Find(kLastActive) : nullptr;
  if (std::optional<base::Time> last =
          stored ? base::ValueToTime(*stored) : std::nullopt) {
    if (when <= *last || (throttle && when - *last < base::Minutes(1))) {
      return;
    }
  }
  ScopedDictPrefUpdate update(profile_->GetPrefs(), prefs::kProfiles);
  update->EnsureDict(id)->Set(kLastActive, base::TimeToValue(when));
}

void ProfileRegistry::TouchThrowaway(const std::string& id) {
  if (auto it = throwaway_.find(id); it != throwaway_.end()) {
    it->second.last_active = base::TimeTicks::Now();
  }
}

base::TimeTicks ProfileRegistry::ThrowawayLastActive(
    const std::string& id) const {
  auto it = throwaway_.find(id);
  return it == throwaway_.end() ? base::TimeTicks() : it->second.last_active;
}

bool ProfileRegistry::Update(const std::string& id, const Identity& identity) {
  if (auto it = throwaway_.find(id); it != throwaway_.end()) {
    DCHECK(!identity.avatar && !identity.persist_session_cookies);
    Entry& entry = it->second.entry;
    if (identity.name) {
      entry.name = identity.name->empty() ? id : *identity.name;
    }
    if (identity.color) {
      entry.color = *identity.color;
    }
    if (identity.idle_timeout) {
      entry.idle_timeout = *identity.idle_timeout;
    }
    return true;
  }
  if (!Exists(id)) {
    return false;
  }
  ScopedDictPrefUpdate update(profile_->GetPrefs(), prefs::kProfiles);
  base::DictValue* dict = update->EnsureDict(id);
  ApplyIdentity(*dict, identity);
  return true;
}

content::StoragePartitionConfig ProfileRegistry::PartitionConfig(
    const std::string& id) const {
  return content::StoragePartitionConfig::Create(profile_, DomainFor(id),
                                                 /*partition_name=*/"",
                                                 /*in_memory=*/IsThrowaway(id));
}

void ProfileRegistry::Delete(const std::string& id, base::OnceClosure done) {
  if (throwaway_.contains(id)) {
    DeleteThrowaway(id, std::move(done));
    return;
  }
  {
    ScopedDictPrefUpdate update(profile_->GetPrefs(), prefs::kProfiles);
    update->Remove(id);
  }
  SetPendingDelete(id, true);
  Obliterate(id, std::move(done));
}

void ProfileRegistry::Obliterate(const std::string& id,
                                 base::OnceClosure done) {
  // Reserved until the data and the caches are gone: a same-id agent created
  // earlier could load its partition after Chromium decided which
  // directories to keep, and lose its new storage.
  deleting_.insert(id);
  profile_->AsyncObliterateStoragePartition(
      DomainFor(id),
      base::BindOnce(
          [](base::WeakPtr<ProfileRegistry> self, std::string id) {
            if (self) {
              self->gc_required_.insert(id);
            }
          },
          weak_factory_.GetWeakPtr(), id),
      base::BindOnce(&ProfileRegistry::OnObliterated,
                     weak_factory_.GetWeakPtr(), id, std::move(done)));
}

void ProfileRegistry::OnObliterated(const std::string& id,
                                    base::OnceClosure done) {
  DCHECK(!Exists(id));
  if (!gc_required_.contains(id)) {
    SetPendingDelete(id, false);
  }
  // The caches outside the profile directory go too (to the trash). If the
  // partition is loaded, the network service may write cache entries again;
  // the startup sweep removes those.
  auto this_one = base::BindRepeating(
      [](const std::string& id, std::string_view name) { return name == id; },
      id);
  file_task_runner_->PostTaskAndReply(
      FROM_HERE,
      base::BindOnce(&TrashPartitionCacheDirs, cache_root_,
                     profile_->GetPath(), this_one),
      base::BindOnce(&ProfileRegistry::OnCacheTrashed,
                     weak_factory_.GetWeakPtr(), id, std::move(done)));
}

void ProfileRegistry::OnCacheTrashed(const std::string& id,
                                     base::OnceClosure done) {
  deleting_.erase(id);
  EmptyCacheTrashLater();
  std::move(done).Run();
}

void ProfileRegistry::EmptyCacheTrashLater() {
  cache_trash_runner_->PostTask(
      FROM_HERE,
      base::BindOnce(&EmptyCacheTrash, cache_root_, profile_->GetPath()));
}

void ProfileRegistry::DeleteThrowaway(const std::string& id,
                                      base::OnceClosure done) {
  const content::StoragePartitionConfig config = PartitionConfig(id);
  throwaway_.erase(id);
  // Its save-text files go with it, on the file sequence: after every write
  // posted while it existed (none are posted from now on, Exists() is false).
  base::OnceClosure delete_secrets = base::BindOnce(
      [](scoped_refptr<base::SequencedTaskRunner> runner,
         base::FilePath profile_path, std::string id, base::OnceClosure done) {
        auto this_one = base::BindRepeating(
            [](const std::string& id, std::string_view name) {
              return name == id;
            },
            id);
        runner->PostTaskAndReply(
            FROM_HERE,
            base::BindOnce(&DeleteThrowawayFiles, profile_path, this_one),
            std::move(done));
      },
      file_task_runner_, profile_->GetPath(), id, std::move(done));
  // The in-memory partition can't be unloaded; empty it (the id is never
  // reused, this frees the memory).
  content::StoragePartition* partition =
      profile_->GetStoragePartition(config, /*can_create=*/false);
  if (!partition) {
    std::move(delete_secrets).Run();
    return;
  }
  partition->ClearData(
      content::StoragePartition::REMOVE_DATA_MASK_ALL,
      /*filter_builder=*/nullptr,
      content::StoragePartition::StorageKeyPolicyMatcherFunction(),
      network::mojom::CookieDeletionFilter::New(),
      /*perform_storage_cleanup=*/false, base::Time(), base::Time::Max(),
      std::move(delete_secrets));
}

void ProfileRegistry::SetPendingDelete(const std::string& id, bool pending) {
  ScopedListPrefUpdate update(profile_->GetPrefs(), prefs::kPendingDeletes);
  update->EraseValue(base::Value(id));
  if (pending) {
    update->Append(id);
  }
}

void ProfileRegistry::FlushCookies(const std::string& id) {
  if (content::StoragePartition* partition = profile_->GetStoragePartition(
          PartitionConfig(id), /*can_create=*/false)) {
    FlushPartition(partition);
  }
}

void ProfileRegistry::FlushAllCookies() {
  profile_->ForEachLoadedStoragePartition(&FlushPartition);
}

}  // namespace shuttle
