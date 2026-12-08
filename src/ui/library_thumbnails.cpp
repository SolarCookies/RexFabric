#include "library_thumbnails.h"

#include <exception>
#include <utility>

#include "../content/game_library.h"
#include "thumbnails.h"

namespace rexfabric::ui {

namespace {

// The most pictures kept: those shown lately, the rest let go and made again when they're shown.
constexpr size_t kKeptPictures = 600;
// How many frames a picture is kept after it was last shown, before it may be let go.
constexpr uint64_t kKeptFrames = 120;
// The most items waiting to be made: the newest asked; older ones scrolled past and are asked again when shown.
constexpr size_t kMostWanted = 96;

}  // namespace

LibraryThumbnails::LibraryThumbnails(MenuModel& model) : model_(model), worker_([this](std::stop_token stop) { Make(stop, work_); }) {}

LibraryThumbnails::~LibraryThumbnails() {
  worker_.request_stop();
  work_.wake.notify_all();
}

void LibraryThumbnails::Make(std::stop_token stop, Work& work) {
  while (!stop.stop_requested()) {
    std::pair<std::string, std::string> next;
    {
      std::unique_lock lock(work.mutex);
      if (!work.wake.wait(lock, stop, [&work] { return !work.wanted.empty(); })) return;
      next = std::move(work.wanted.front());
      work.wanted.pop_front();
    }
    std::optional<content::LibraryPicture> picture;
    const content::LibraryKindDecl* kind = content::FindLibraryKind(next.second);
    if (kind != nullptr && kind->thumbnail) {
      try {
        picture = kind->thumbnail(next.first);
      } catch (const std::exception&) {
        picture.reset();
      }
    }
    // A picture its pixels don't fill shows nothing.
    if (picture && (picture->width == 0 || picture->height == 0 || picture->rgba.size() < size_t(picture->width) * picture->height * 4)) picture.reset();
    std::lock_guard lock(work.mutex);
    work.finished[next.first] = std::move(picture);
  }
}

void LibraryThumbnails::Poll() {
  ++frame_;
  std::map<std::string, std::optional<content::LibraryPicture>> finished;
  {
    std::lock_guard lock(work_.mutex);
    finished.swap(work_.finished);
    while (work_.wanted.size() > kMostWanted) {
      asked_.erase(work_.wanted.back().first);
      work_.wanted.pop_back();
    }
  }
  for (auto& [id, picture] : finished) {
    asked_.erase(id);
    made_[id] = Made{.picture = std::move(picture), .version = next_version_++, .used = frame_};
  }
  if (made_.size() > kKeptPictures) std::erase_if(made_, [this](const auto& entry) { return entry.second.used + kKeptFrames < frame_; });
}

bool LibraryThumbnails::Draw(ImDrawList* draw, const std::string& id, const std::string& kind, const ImVec2& min, float side, float alpha) {
  if (const auto found = made_.find(id); found != made_.end()) {
    Made& made = found->second;
    made.used = frame_;
    if (!made.picture) return false;
    const ImTextureID texture = model_.CodePicture("library-thumbnail:" + id, made.version, made.picture->width, made.picture->height, made.picture->rgba);
    if (texture == ImTextureID_Invalid) return false;
    DrawFitted(draw, texture, made.picture->width, made.picture->height, min, side, alpha);
    return true;
  }
  const content::LibraryKindDecl* decl = content::FindLibraryKind(kind);
  if (decl == nullptr || !decl->thumbnail || asked_.contains(id)) return false;
  asked_.insert(id);
  {
    std::lock_guard lock(work_.mutex);
    work_.wanted.emplace_front(id, kind);
  }
  work_.wake.notify_one();
  return false;
}

}  // namespace rexfabric::ui
