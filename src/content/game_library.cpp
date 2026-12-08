#include "game_library.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <utility>

#include "../log.h"

namespace rexfabric::content {
namespace {

struct Registry {
  std::mutex mutex;
  std::optional<GameLibraryDecl> library;
  std::map<std::string, LibraryKindDecl> kinds;  // by lower case kind
  std::shared_ptr<const LibraryTree> tree = std::make_shared<LibraryTree>();
};

Registry& Get() {
  static Registry registry;
  return registry;
}

std::string Lower(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower;
}

bool LessIgnoringCase(std::string_view a, std::string_view b) { return Lower(a) < Lower(b); }

std::string_view ParentOf(std::string_view path) {
  const size_t slash = path.rfind('/');
  return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

std::string_view LastPart(std::string_view path) {
  const size_t slash = path.rfind('/');
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// The folder at `path`, made with every folder above it when it isn't there yet.
LibraryFolder& FolderAt(LibraryTree& tree, std::string_view path) {
  const std::string key = Lower(path);
  if (const auto found = tree.folders.find(key); found != tree.folders.end()) return found->second;
  LibraryFolder& folder = tree.folders[key];
  folder.path = std::string(path);
  if (!path.empty()) FolderAt(tree, ParentOf(path)).folders.push_back(std::string(path));
  return folder;
}

std::shared_ptr<const LibraryTree> MakeTree(std::vector<LibraryItem> items, uint64_t revision) {
  auto tree = std::make_shared<LibraryTree>();
  tree->revision = revision;
  tree->items = std::move(items);
  tree->lower_names.reserve(tree->items.size());
  tree->lower_search.reserve(tree->items.size());
  FolderAt(*tree, {});
  for (size_t i = 0; i < tree->items.size(); ++i) {
    const LibraryItem& item = tree->items[i];
    tree->lower_names.push_back(Lower(LibraryLabel(item)));
    tree->lower_search.push_back(Lower(item.path + " " + item.id));
    if (!tree->by_id.try_emplace(Lower(item.id), i).second) RF_ERROR("content: the game library has {} twice", item.id);
    FolderAt(*tree, ParentOf(item.path)).items.push_back(i);
  }
  for (auto& [key, folder] : tree->folders) {
    std::sort(folder.folders.begin(), folder.folders.end(), [](const std::string& a, const std::string& b) { return LessIgnoringCase(LastPart(a), LastPart(b)); });
    std::sort(folder.items.begin(), folder.items.end(), [&tree](size_t a, size_t b) { return tree->lower_names[a] < tree->lower_names[b]; });
  }
  return tree;
}

}  // namespace

const LibraryFolder* LibraryTree::Folder(std::string_view path) const {
  const auto found = folders.find(Lower(path));
  return found != folders.end() ? &found->second : nullptr;
}

const LibraryItem* LibraryTree::ItemById(std::string_view id) const {
  const auto found = by_id.find(Lower(id));
  return found != by_id.end() ? &items[found->second] : nullptr;
}

bool DeclareGameLibrary(GameLibraryDecl decl) {
  if (!decl.items || !decl.revision) {
    RF_ERROR("content: the game library {} has nothing listing its items", decl.folder);
    return false;
  }
  if (decl.folder.empty()) decl.folder = "Game Assets";
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  if (registry.library) {
    RF_ERROR("content: the game library {} is declared after {}", decl.folder, registry.library->folder);
    return false;
  }
  registry.library = std::move(decl);
  return true;
}

bool DeclareLibraryKind(LibraryKindDecl decl) {
  if (decl.kind.empty()) {
    RF_ERROR("content: a game library kind has no name");
    return false;
  }
  if (decl.label.empty()) decl.label = decl.kind;
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const std::string key = Lower(decl.kind);
  if (registry.kinds.contains(key)) {
    RF_ERROR("content: the game library kind {} is declared twice", decl.kind);
    return false;
  }
  registry.kinds.emplace(key, std::move(decl));
  return true;
}

bool HasLibrary() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  return registry.library.has_value();
}

std::string LibraryFolderName() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  return registry.library ? registry.library->folder : std::string();
}

std::string LibraryHelp() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  return registry.library ? registry.library->help : std::string();
}

std::shared_ptr<const LibraryTree> CurrentLibrary() {
  Registry& registry = Get();
  std::function<std::vector<LibraryItem>()> items;
  uint64_t revision = 0;
  {
    std::lock_guard lock(registry.mutex);
    if (!registry.library) return registry.tree;
    revision = registry.library->revision();
    if (revision == registry.tree->revision) return registry.tree;
    items = registry.library->items;
  }
  // Made outside the lock: the game's list may take a while, and nothing else here waits on it.
  std::shared_ptr<const LibraryTree> tree = MakeTree(items(), revision);
  std::lock_guard lock(registry.mutex);
  registry.tree = std::move(tree);
  return registry.tree;
}

std::string LibraryStatus() {
  Registry& registry = Get();
  std::function<std::string()> status;
  {
    std::lock_guard lock(registry.mutex);
    if (registry.library) status = registry.library->status;
  }
  return status ? status() : std::string();
}

const LibraryKindDecl* FindLibraryKind(std::string_view kind) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const auto found = registry.kinds.find(Lower(kind));
  return found != registry.kinds.end() ? &found->second : nullptr;
}

namespace {

// What OpenLibraryItem asked for. The UI thread's alone.
std::vector<std::string>& Opens() {
  static std::vector<std::string> opens;
  return opens;
}

// The viewport values views set, by lower case id. The UI thread's alone.
std::map<std::string, std::string>& ViewportValues() {
  static std::map<std::string, std::string> values;
  return values;
}

constexpr std::string_view kNoViewportValue = "{}";

}  // namespace

void OpenLibraryItem(std::string_view id) { Opens().emplace_back(id); }

std::vector<std::string> TakeLibraryOpens() { return std::exchange(Opens(), {}); }

void SetLibraryViewportValue(std::string_view id, std::string json) { ViewportValues()[Lower(id)] = std::move(json); }

std::string LibraryViewportValue(std::string_view id) {
  const auto found = ViewportValues().find(Lower(id));
  return found != ViewportValues().end() ? found->second : std::string(kNoViewportValue);
}

void ForgetLibraryViewportValue(std::string_view id) { ViewportValues().erase(Lower(id)); }

std::string LibraryLabel(const LibraryItem& item) { return item.label.empty() ? std::string(LastPart(item.path)) : item.label; }

}  // namespace rexfabric::content
