// The content browser's pictures of the game library's items (docs/content_and_classes.md, The game library): what an
// item's kind makes of it (LibraryKindDecl::thumbnail), shown on its tile in place of the kind's card.
//
// They're made on a thread of their own, one at a time, only for the tiles drawn: the one asked for last is made first,
// so scrolling makes what comes into view, and what scrolled past before it was made is no longer asked for. Made ones
// are kept in memory while they're shown and for a while after, up to kKeptPictures; none is written to disk, as the
// game's files don't change.
//
//   LibraryThumbnails pictures(model);
//   pictures.Poll();                                          // once a frame
//   if (!pictures.Draw(draw, item.id, item.kind, min, side)) ...  // the card

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include <imgui.h>
#include <rexfabric/content.h>

#include "menu_model.h"

namespace rexfabric::ui {

class LibraryThumbnails {
 public:
  explicit LibraryThumbnails(MenuModel& model);
  ~LibraryThumbnails();
  LibraryThumbnails(const LibraryThumbnails&) = delete;
  LibraryThumbnails& operator=(const LibraryThumbnails&) = delete;

  // Once a frame, before anything is drawn: made pictures taken in, what's no longer shown let go.
  void Poll();
  // Draws the item's picture into the square at `min`, `side` wide, every colour's alpha times `alpha`; false when it has
  // none to show (yet, or its kind makes none), for the caller's card. Asks for it to be made when it isn't.
  bool Draw(ImDrawList* draw, const std::string& id, const std::string& kind, const ImVec2& min, float side, float alpha = 1.0f);

 private:
  // A picture made, or none for an item that has none; `version` names its pixels for MenuModel::CodePicture.
  struct Made {
    std::optional<content::LibraryPicture> picture;
    uint64_t version = 0;
    uint64_t used = 0;  // the frame it was last shown in
  };

  // What the UI thread and the worker share.
  struct Work {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::deque<std::pair<std::string, std::string>> wanted;  // id and kind, the newest first
    std::map<std::string, std::optional<content::LibraryPicture>> finished;
  };

  static void Make(std::stop_token stop, Work& work);

  MenuModel& model_;
  std::map<std::string, Made> made_;
  std::set<std::string> asked_;  // wanted or being made
  uint64_t frame_ = 0;
  uint64_t next_version_ = 1;
  Work work_;
  // Last, so it's stopped and joined before what it uses goes.
  std::jthread worker_;
};

}  // namespace rexfabric::ui
