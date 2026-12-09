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
  std::map<std::string, std::string> values;  // its own values for exposed properties, by lower case key, JSON text
  std::vector<uint32_t> avatars;
  std::vector<std::string> patches;  // the patch each of `avatars` is, by its path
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

// An exposed property's key: its patch, its component and its own name.
std::string ExposedKey(std::string_view patch, std::string_view component, std::string_view property) { return std::string(patch) + "/" + std::string(component) + "/" + std::string(property); }

// A patch's components with an object's own values for their exposed properties in place of the patch's.
std::vector<Component> WithValues(const std::string& patch, std::vector<Component> components, const std::map<std::string, std::string>& values) {
  if (values.empty()) return components;
  for (Component& component : components) {
    for (const std::string& name : component.exposed) {
      const auto found = values.find(Lower(ExposedKey(patch, component.name, name)));
      if (found == values.end()) continue;
      nlohmann::json value = nlohmann::json::parse(found->second, nullptr, false);
      if (value.is_discarded()) continue;
      std::string key = name;
      for (const auto& [held, ignored] : component.properties.items()) {
        if (Lower(held) == Lower(name)) key = held;
      }
      component.properties[key] = std::move(value);
    }
    component.children = WithValues(patch, std::move(component.children), values);
  }
  return components;
}

std::map<std::string, std::string> LowerKeys(const std::map<std::string, std::string>& values) {
  std::map<std::string, std::string> lower;
  for (const auto& [key, value] : values) lower[Lower(key)] = value;
  return lower;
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
  return PatchTargetView{.kind = target->decl.kind, .help = target->decl.help, .for_class = target->decl.for_class, .keys = target->decl.keys(), .preview = target->decl.preview, .thumbnail = target->decl.thumbnail, .thumbnail_preview = target->decl.thumbnail_preview};
}

void ObjectEntered(std::string_view kind, const Object& object, std::vector<std::string> keys, std::map<std::string, std::string> values) {
  if (!object) return;
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  if (!FindTarget(registry, kind)) return;
  keys = LowerAll(keys);
  values = LowerKeys(values);
  const SeenKey key{object.address, Lower(kind)};
  const auto found = registry.seen.find(key);
  if (found != registry.seen.end()) {
    Seen& seen = found->second;
    if (seen.object == object && seen.keys == keys && seen.values == values) return;
    registry.releasing.insert(registry.releasing.end(), seen.avatars.begin(), seen.avatars.end());
  }
  // No keys of the kind: it's no longer seen as one, and its patches of the kind come off.
  if (keys.empty()) {
    if (found != registry.seen.end()) registry.seen.erase(found);
    return;
  }
  registry.seen[key] = Seen{.object = object, .kind = std::string(kind), .keys = std::move(keys), .values = std::move(values), .said = registry.next_said++};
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

namespace {

// A patch's components as viewport parts: each placed from the one it's under, named by the patch and its own name.
void AddParts(const std::string& patch, const std::vector<Component>& components, const ViewportPart* parent, std::vector<ViewportPart>& parts) {
  for (const Component& component : components) {
    const std::shared_ptr<const ComponentType> type = FindComponentType(component.type);
    // A component without a place of its own is where the one above it is.
    const bool has_place = !type || type->transform;
    const Transform from = parent ? parent->world : Transform{};
    ViewportPart part{.name = patch + "/" + component.name, .type = component.type, .world = has_place ? Compose(from, component.transform) : from, .parent = parent ? parent->name : std::string(), .local = has_place ? component.transform : Transform{}};
    if (type) part.values = ComponentValues(*type, component);
    parts.push_back(std::move(part));
    const ViewportPart placed = parts.back();
    AddParts(patch, component.children, &placed, parts);
  }
}

}  // namespace

std::vector<ViewportPart> PatchViewportParts(std::string_view kind, const std::vector<std::string>& keys, const std::map<std::string, std::string>& values) {
  const std::vector<std::string> wanted = LowerAll(keys);
  std::vector<Patch> patches;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    for (const Patch& patch : registry.patches) {
      const bool names = Lower(patch.kind) == Lower(kind) && std::any_of(wanted.begin(), wanted.end(), [&patch](const std::string& key) { return std::find(patch.keys.begin(), patch.keys.end(), key) != patch.keys.end(); });
      if (names) patches.push_back(patch);
    }
  }
  std::vector<ViewportPart> parts;
  const std::map<std::string, std::string> lower = LowerKeys(values);
  for (const Patch& patch : patches) AddParts(patch.path, WithValues(patch.path, patch.components, lower), nullptr, parts);
  return parts;
}

namespace {

// Each exposed property of a patch's components, their children's after them.
void AddExposed(const std::string& patch, const std::vector<Component>& components, std::vector<ExposedProperty>& out) {
  for (const Component& component : components) {
    const std::shared_ptr<const ComponentType> type = FindComponentType(component.type);
    for (const std::string& name : component.exposed) {
      if (!type) continue;
      const auto property = std::find_if(type->properties.begin(), type->properties.end(), [&name](const Property& held) { return Lower(held.name) == Lower(name); });
      if (property == type->properties.end()) continue;
      nlohmann::json value = property->value;
      for (const auto& [held, set] : component.properties.items()) {
        if (Lower(held) == Lower(name)) value = set;
      }
      out.push_back({.key = ExposedKey(patch, component.name, property->name), .patch = patch, .component = component.name, .name = property->name, .type = property->type, .value = value.dump(), .help = property->help});
    }
    AddExposed(patch, component.children, out);
  }
}

}  // namespace

std::vector<ExposedProperty> PatchExposedProperties(std::string_view kind, const std::vector<std::string>& keys) {
  const std::vector<std::string> wanted = LowerAll(keys);
  std::vector<Patch> patches;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    for (const Patch& patch : registry.patches) {
      const bool names = Lower(patch.kind) == Lower(kind) && std::any_of(wanted.begin(), wanted.end(), [&patch](const std::string& key) { return std::find(patch.keys.begin(), patch.keys.end(), key) != patch.keys.end(); });
      if (names) patches.push_back(patch);
    }
  }
  std::vector<ExposedProperty> exposed;
  for (const Patch& patch : patches) AddExposed(patch.path, patch.components, exposed);
  return exposed;
}

namespace {

// The component of a patch's components named so, any case, among their children too; null for none.
const Component* FindComponent(const std::vector<Component>& components, std::string_view name) {
  for (const Component& component : components) {
    if (Lower(component.name) == Lower(name)) return &component;
    if (const Component* below = FindComponent(component.children, name)) return below;
  }
  return nullptr;
}

}  // namespace

bool SetExposedValue(std::string_view kind, const Object& object, std::string_view key, std::string_view value, std::string* why) {
  const auto fail = [why](std::string reason) {
    if (why) *why = std::move(reason);
    return false;
  };
  // The key's parts: the patch (none for any), the component and the property, its last two.
  const size_t last = key.rfind('/');
  const size_t before = last == std::string_view::npos || last == 0 ? std::string_view::npos : key.rfind('/', last - 1);
  if (last == std::string_view::npos) return fail("\"" + std::string(key) + "\" isn't a component and a property (\"Fire/colour\")");
  const std::string property(key.substr(last + 1));
  const std::string component(before == std::string_view::npos ? key.substr(0, last) : key.substr(before + 1, last - before - 1));
  const std::string patch(before == std::string_view::npos ? std::string_view() : key.substr(0, before));
  // The object's avatars of that kind's patches, with the patches they are.
  std::vector<std::pair<uint32_t, Patch>> adopted;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.seen.find({object.address, Lower(kind)});
    if (found == registry.seen.end()) return fail("no " + std::string(kind) + " patch has it");
    const Seen& seen = found->second;
    for (size_t i = 0; i < seen.avatars.size() && i < seen.patches.size(); ++i) {
      if (!patch.empty() && Lower(seen.patches[i]) != Lower(patch)) continue;
      const auto held = std::find_if(registry.patches.begin(), registry.patches.end(), [&seen, i](const Patch& loaded) { return Lower(loaded.path) == Lower(seen.patches[i]); });
      if (held != registry.patches.end()) adopted.emplace_back(seen.avatars[i], *held);
    }
  }
  nlohmann::json parsed = nlohmann::json::parse(value, nullptr, false);
  if (parsed.is_discarded()) parsed = std::string(value);
  for (const auto& [avatar, held] : adopted) {
    const Component* found = FindComponent(held.components, component);
    if (!found) continue;
    const bool exposed = std::any_of(found->exposed.begin(), found->exposed.end(), [&property](const std::string& name) { return Lower(name) == Lower(property); });
    if (!exposed) return fail(component + "'s " + property + " isn't exposed in " + held.path);
    return SetComponentValue(avatar, found->name, property, parsed, why);
  }
  return fail("none of its " + std::string(kind) + " patches has a component " + component);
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
        seen.patches.clear();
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
        if (Names(patch, seen)) adoptions.push_back({.seen = key, .said = seen.said, .patch = patch.path, .for_class = target->decl.for_class, .backing = target->backing, .components = WithValues(patch.path, patch.components, seen.values)});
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
        found->second.patches.push_back(adoption.patch);
        kept = true;
      }
    }
    if (!kept) RemoveAvatar(id);
  }
}

}  // namespace rexfabric::content
