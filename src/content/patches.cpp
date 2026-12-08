#include "patches.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

#include "../log.h"
#include "assets.h"
#include "avatars.h"
#include "classes.h"
#include "components.h"

namespace rexfabric::content {
namespace {

std::string Lower(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower;
}

std::vector<std::string> LowerAll(const std::vector<std::string>& texts) {
  std::vector<std::string> lower;
  for (const std::string& text : texts) lower.push_back(Lower(text));
  return lower;
}

// A target the game declared, with the backing its adopted avatars have.
struct Target {
  PatchTargetDecl decl;
  std::shared_ptr<const BackingDecl> backing;
};

// A loaded patch: its target's kind, the keys it names (lower case) and its components.
struct Patch {
  std::string mod;
  std::string path;
  std::string kind;
  std::vector<std::string> keys;
  std::vector<Component> components;
};

// One of the game's objects in the world with keys of one kind, as the game said, and the avatars that kind's patches
// gave it. An object can be seen under several kinds at once (a pinata by its tag, and by the pattern it wears).
struct Seen {
  Object object;
  std::string kind;
  std::vector<std::string> keys;  // lower case
  std::vector<uint32_t> avatars;
  // Its patches have adopted it since it was last said or the patches were loaded.
  bool adopted = false;
  // Goes up each time it's said again, so an adoption that started before is known to be stale.
  uint64_t said = 0;
};

// What an object is seen as: its address and the kind, lower case.
using SeenKey = std::pair<uint32_t, std::string>;

struct Registry {
  std::mutex mutex;
  std::vector<std::shared_ptr<const Target>> targets;
  std::vector<Patch> patches;
  std::map<SeenKey, Seen> seen;  // an object's kinds next to each other
  // Avatars to remove on the next tick: an object said again with other keys had them.
  std::vector<uint32_t> releasing;
  // The patches were loaded again: every object is adopted again.
  bool reload = false;
  uint64_t next_said = 1;
};

Registry& Get() {
  static auto* registry = new Registry();
  return *registry;
}

std::shared_ptr<const Target> FindTarget(Registry& registry, std::string_view kind) {
  const std::string lower = Lower(kind);
  const auto found = std::find_if(registry.targets.begin(), registry.targets.end(), [&lower](const auto& target) { return Lower(target->decl.kind) == lower; });
  return found != registry.targets.end() ? *found : nullptr;
}

// The object an adopted avatar's handle (its address) stands for, while it's in the world.
std::optional<Object> SeenObject(uint64_t handle) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const uint32_t address = static_cast<uint32_t>(handle);
  const auto found = registry.seen.lower_bound({address, std::string()});
  return found != registry.seen.end() && found->first.first == address ? std::optional<Object>(found->second.object) : std::nullopt;
}

// The backing of a target's adopted avatars: the object's place is the target's to say, and nothing of the game's is
// made, moved or removed.
std::shared_ptr<const BackingDecl> AdoptedBacking(const PatchTargetDecl& decl) {
  return std::make_shared<const BackingDecl>(BackingDecl{
      .path = decl.for_class + " patched by " + decl.kind,
      .help = decl.help,
      .for_class = decl.for_class,
      .make = [](const Transform&, const AvatarValues&) -> uint64_t { throw std::runtime_error("an adopted object is the game's own: nothing makes it"); },
      .where = [where = decl.where](uint64_t handle, Transform& at) {
        const std::optional<Object> object = SeenObject(handle);
        return object && where(*object, at);
      },
      .move = [](uint64_t, const Transform&) { throw std::runtime_error("an adopted object is the game's own: the game moves it"); },
      .remove = [](uint64_t) {},
      .object = [](uint64_t handle) { return SeenObject(handle).value_or(Object{}); }});
}

bool HasTarget(std::string_view kind) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  return FindTarget(registry, kind) != nullptr;
}

bool Names(const Patch& patch, const Seen& seen) {
  return Lower(patch.kind) == Lower(seen.kind) && std::any_of(seen.keys.begin(), seen.keys.end(), [&patch](const std::string& key) { return std::find(patch.keys.begin(), patch.keys.end(), key) != patch.keys.end(); });
}

// One adoption to make outside the lock, as adopting runs the components and their events.
struct Adoption {
  SeenKey seen;
  uint64_t said = 0;
  std::string patch;
  std::string for_class;
  std::shared_ptr<const BackingDecl> backing;
  std::vector<Component> components;
};

}  // namespace

bool DeclarePatchTarget(PatchTargetDecl decl) {
  if (decl.kind.empty() || !decl.keys || !decl.where) {
    RF_ERROR("content: the game's patch target {} lacks a kind, keys or where", decl.kind);
    return false;
  }
  const std::optional<Class> for_class = FindClass(decl.for_class);
  if (!for_class || !for_class->mod.empty()) {
    RF_ERROR("content: the game's patch target {} is for {}, which isn't one of the game's classes", decl.kind, decl.for_class);
    return false;
  }
  decl.for_class = for_class->path;
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  if (FindTarget(registry, decl.kind)) {
    RF_ERROR("content: the game's patch target {} is declared twice", decl.kind);
    return false;
  }
  auto target = std::make_shared<Target>();
  target->backing = AdoptedBacking(decl);
  target->decl = std::move(decl);
  registry.targets.push_back(std::move(target));
  return true;
}

std::vector<std::string> PatchTargetKinds() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  std::vector<std::string> kinds;
  for (const auto& target : registry.targets) kinds.push_back(target->decl.kind);
  return kinds;
}

std::optional<PatchTargetView> FindPatchTarget(std::string_view kind) {
  std::shared_ptr<const Target> target;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    target = FindTarget(registry, kind);
  }
  if (!target) return std::nullopt;
  return PatchTargetView{.kind = target->decl.kind, .help = target->decl.help, .for_class = target->decl.for_class, .keys = target->decl.keys()};
}

void ObjectEntered(std::string_view kind, const Object& object, std::vector<std::string> keys) {
  if (!object) return;
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  if (!FindTarget(registry, kind)) return;
  keys = LowerAll(keys);
  const SeenKey key{object.address, Lower(kind)};
  const auto found = registry.seen.find(key);
  if (found != registry.seen.end()) {
    Seen& seen = found->second;
    if (seen.object == object && seen.keys == keys) return;
    registry.releasing.insert(registry.releasing.end(), seen.avatars.begin(), seen.avatars.end());
  }
  // No keys of the kind: it's no longer seen as one, and its patches of the kind come off.
  if (keys.empty()) {
    if (found != registry.seen.end()) registry.seen.erase(found);
    return;
  }
  registry.seen[key] = Seen{.object = object, .kind = std::string(kind), .keys = std::move(keys), .said = registry.next_said++};
}

void ObjectLeft(const Object& object) {
  std::vector<uint32_t> avatars;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    auto it = registry.seen.lower_bound({object.address, std::string()});
    while (it != registry.seen.end() && it->first.first == object.address) {
      avatars.insert(avatars.end(), it->second.avatars.begin(), it->second.avatars.end());
      it = registry.seen.erase(it);
    }
  }
  for (auto it = avatars.rbegin(); it != avatars.rend(); ++it) RemoveAvatar(*it);
}

void LoadPatches(const std::vector<ModInfo>& mods) {
  std::vector<Patch> loaded;
  for (const ModInfo& mod : mods) {
    for (const AssetInfo& info : ScanContent(mod).assets) {
      if (info.kind != AssetKind::kAvatarPatch) continue;
      std::string error;
      std::optional<AvatarPatchAsset> asset = ReadAvatarPatchAsset(info.file, &error);
      if (!asset) {
        RF_WARN("content: [{}] {}: {}", mod.folder, info.path, error);
        continue;
      }
      if (!HasTarget(asset->target)) {
        RF_WARN("content: [{}] {}: the game has no patch target \"{}\"", mod.folder, info.path, asset->target);
        continue;
      }
      std::vector<std::string> taken;
      if (!CheckComponents(asset->components, taken, &error)) {
        RF_WARN("content: [{}] {}: {}", mod.folder, info.path, error);
        continue;
      }
      loaded.push_back({.mod = mod.folder, .path = info.path, .kind = asset->target, .keys = LowerAll(asset->keys), .components = std::move(asset->components)});
    }
  }
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  RF_INFO("content: {} avatar patches", loaded.size());
  registry.patches = std::move(loaded);
  registry.reload = true;
}

void TickPatches() {
  std::vector<uint32_t> releasing;
  std::vector<Adoption> adoptions;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    if (registry.reload) {
      for (auto& [address, seen] : registry.seen) {
        releasing.insert(releasing.end(), seen.avatars.begin(), seen.avatars.end());
        seen.avatars.clear();
        seen.adopted = false;
      }
      registry.reload = false;
    }
    releasing.insert(releasing.end(), registry.releasing.begin(), registry.releasing.end());
    registry.releasing.clear();
    for (auto& [key, seen] : registry.seen) {
      if (seen.adopted) continue;
      seen.adopted = true;
      const std::shared_ptr<const Target> target = FindTarget(registry, seen.kind);
      if (!target) continue;
      for (const Patch& patch : registry.patches) {
        if (Names(patch, seen)) adoptions.push_back({.seen = key, .said = seen.said, .patch = patch.path, .for_class = target->decl.for_class, .backing = target->backing, .components = patch.components});
      }
    }
  }
  for (const uint32_t id : releasing) RemoveAvatar(id);
  for (const Adoption& adoption : adoptions) {
    std::string why;
    const uint32_t id = AdoptAvatar(adoption.for_class, adoption.backing, adoption.seen.first, adoption.components, &why);
    if (id == 0) {
      RF_WARN("content: {} couldn't adopt an object: {}", adoption.patch, why);
      continue;
    }
    bool kept = false;
    {
      Registry& registry = Get();
      std::lock_guard lock(registry.mutex);
      // It left, or was said again, while its components attached.
      const auto found = registry.seen.find(adoption.seen);
      if (found != registry.seen.end() && found->second.said == adoption.said) {
        found->second.avatars.push_back(id);
        kept = true;
      }
    }
    if (!kept) RemoveAvatar(id);
  }
}

}  // namespace rexfabric::content
