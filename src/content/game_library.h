// The game library (docs/content_and_classes.md, The game library): what the game declared (rexfabric/content.h,
// DeclareGameLibrary), and its items made into a tree of folders for the content browser, made again only when the
// game says its items changed.

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rexfabric/content.h>

namespace rexfabric::content {

// One folder of the library: the folders and items directly in it, each sorted by name, ignoring case.
struct LibraryFolder {
  std::string path;  // below the library's folder; empty for the top
  std::vector<std::string> folders;
  std::vector<size_t> items;  // into LibraryTree::items
};

// The library's items as one tree. Never changed once made: a new one is made when the items change.
struct LibraryTree {
  uint64_t revision = 0;
  std::vector<LibraryItem> items;
  std::vector<std::string> lower_names;   // each item's label as shown, lower case, for sorting
  std::vector<std::string> lower_search;  // each item's path and id, lower case, for search
  std::map<std::string, LibraryFolder> folders;  // by lower case path
  std::map<std::string, size_t> by_id;           // into items, by lower case id

  const LibraryFolder* Folder(std::string_view path) const;
  // The item with this id; null for none.
  const LibraryItem* ItemById(std::string_view id) const;
};

// Whether the game declared a library, and its folder's name and help.
bool HasLibrary();
std::string LibraryFolderName();
std::string LibraryHelp();

// The tree as the library's items are now, made again when its revision changed; never null. On the UI thread.
std::shared_ptr<const LibraryTree> CurrentLibrary();
// What the library is doing, empty for nothing to say.
std::string LibraryStatus();

// A kind the game declared, null for one it didn't. Kinds are declared before Start and never go, so it stays good.
const LibraryKindDecl* FindLibraryKind(std::string_view kind);

// The items OpenLibraryItem asked for since this was last called, in order, for the content browser to open. On the UI
// thread.
std::vector<std::string> TakeLibraryOpens();

// The item's editor closed: its viewport is built from "{}" again when it's next opened. On the UI thread.
void ForgetLibraryViewportValue(std::string_view id);

// An item's label as shown: its own, else the last part of its path.
std::string LibraryLabel(const LibraryItem& item);

}  // namespace rexfabric::content
