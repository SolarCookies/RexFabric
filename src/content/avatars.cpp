#include "avatars.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <unordered_map>
#include <unordered_set>

#include "../log.h"
#include "classes.h"
#include "components.h"
#include "types.h"

namespace rexfabric::content {
namespace {

std::string Lower(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower;
}

bool Same(std::string_view a, std::string_view b) { return Lower(a) == Lower(b); }

// A component of a spawned avatar: its type, where it hangs, its values as content keeps them and as its type's
// functions are given them, and its own state.
struct Part {
  uint32_t id = 0;  // its own, as its events are fired with
  std::shared_ptr<const ComponentType> type;
  std::string name;
  int parent = -1;  // the part it's on, or -1 for the avatar
  Transform local;
  nlohmann::json set = nlohmann::json::object();
  std::map<std::string, PropertyValue> values;
  std::any state;
  bool ticking = true;
  // Where its type's socket (ComponentDecl::socket) put it when last asked, under the registry's lock; none for a part
  // its avatar places.
  std::optional<Transform> socket;
};

struct Avatar {
  uint32_t id = 0;
  std::string path;
  std::shared_ptr<const BackingDecl> backing;
  uint64_t handle = 0;
  // The game's object its backing is, or none, as the backing said when it started.
  Object object;
  // Under the registry's lock: where it is, its property values, whether it's saved with its world, and whether it was
  // removed.
  Transform at;
  std::vector<Property> properties;
  bool saved = false;
  // One of the game's own objects an avatar patch adopted (AdoptAvatar): it stays through a reload of the scripts.
  bool adopted = false;
  bool removed = false;
  // Its removed event has started: a remove from inside it does nothing more.
  bool leaving = false;
  // Only on the game's thread.
  std::vector<Part> parts;
};

struct Registry {
  std::mutex mutex;
  std::vector<std::shared_ptr<Avatar>> avatars;
  // Removed by RemoveAllAvatars, to dispose of on the next tick.
  std::vector<std::shared_ptr<Avatar>> leaving;
  // The avatars forgotten because their backing went with its world. Ids are never used twice.
  std::unordered_set<uint32_t> went_with_world;
  uint32_t next_id = 1;
  // Told once an avatar is gone for good (OnAvatarGone).
  std::function<void(uint32_t id)> gone;
  // The avatars that fire their spawned event again on the next tick (AnnounceAvatars).
  std::vector<uint32_t> announce;
  // The parts of the avatars there, by their own ids: the avatar and the part's index in it.
  std::unordered_map<uint32_t, std::pair<std::weak_ptr<Avatar>, size_t>> parts;

  std::shared_ptr<Avatar> Find(uint32_t id) const {
    const auto found = std::find_if(avatars.begin(), avatars.end(), [id](const auto& avatar) { return avatar->id == id; });
    return found != avatars.end() ? *found : nullptr;
  }

  std::shared_ptr<Avatar> Take(uint32_t id) {
    const auto found = std::find_if(avatars.begin(), avatars.end(), [id](const auto& avatar) { return avatar->id == id; });
    if (found == avatars.end()) return nullptr;
    std::shared_ptr<Avatar> taken = *found;
    taken->removed = true;
    avatars.erase(found);
    return taken;
  }
};

Registry& Get() {
  static auto* registry = new Registry();
  return *registry;
}

// RexFabric's own avatar events (content.h), each fired with the avatar's id first.
struct AvatarEvents {
  Event spawned{kAvatarSpawned};
  Event tick{kAvatarTick};
  Event removed{kAvatarRemoved};
  Event attached{kComponentAttached};
  Event part_tick{kComponentTick};
  Event detached{kComponentDetached};
};

const AvatarEvents& Events() {
  static const AvatarEvents events;
  return events;
}

AvatarValues ValuesOf(const std::vector<Property>& properties) {
  AvatarValues values;
  for (const Property& property : properties) PutValue(values, property.name, property.type, property.value);
  return values;
}

// Runs one of the game's functions, logging a throw; false when it threw.
bool Guarded(const Avatar& avatar, std::string_view what, const std::function<void()>& run) {
  try {
    run();
    return true;
  } catch (const std::exception& error) {
    RF_WARN("content: avatar {} of {}: {}: {}", avatar.id, avatar.path, what, error.what());
    return false;
  }
}

// The class's components as the avatar's parts, each after the one it's on.
void AddParts(const std::vector<Component>& components, int parent, std::vector<Part>& parts) {
  for (const Component& component : components) {
    std::shared_ptr<const ComponentType> type = FindComponentType(component.type);
    if (!type) continue;  // checked as the class loaded; gone only if the game took it away
    Part part{.type = type, .name = component.name, .parent = parent, .local = component.transform};
    for (const Property& property : type->properties) {
      const auto found = component.properties.find(property.name);
      part.set[property.name] = found != component.properties.end() ? *found : property.value;
    }
    part.values = ComponentValues(*type, component);
    parts.push_back(std::move(part));
    AddParts(component.children, static_cast<int>(parts.size()) - 1, parts);
  }
}

// Calls `function` (attach, tick or detach) of one part, where the avatar and the parts above it put it now.
void RunPart(Avatar& avatar, size_t index, const std::vector<Transform>& world, double seconds, const std::function<void(ComponentContext&)>& function, std::string_view what) {
  Part& part = avatar.parts[index];
  if (!function) return;
  ComponentContext context{.avatar = avatar.id, .id = part.id, .type = part.type->path, .avatar_class = avatar.path, .object = avatar.object, .name = part.name, .world = world[index], .properties = part.values, .seconds = seconds, .state = std::move(part.state)};
  const bool ran = Guarded(avatar, std::string(what) + " of " + part.name, [&] { function(context); });
  part.state = std::move(context.state);
  if (!ran && what == "tick") part.ticking = false;
}

// Where each part is in the world, the avatar being at `at`: on the part above it, or where its socket last put it.
std::vector<Transform> PartPlaces(const Avatar& avatar, const Transform& at) {
  std::vector<Transform> world;
  world.reserve(avatar.parts.size());
  for (const Part& part : avatar.parts) {
    const Transform& base = part.socket ? *part.socket : part.parent < 0 ? at : world[static_cast<size_t>(part.parent)];
    world.push_back(Compose(base, part.local));
  }
  return world;
}

// Asks each socketed part's type where the game puts it now. On the thread avatars tick on.
void FindSockets(Avatar& avatar) {
  for (Part& part : avatar.parts) {
    if (!part.type->socket) continue;
    std::optional<Transform> at;
    Guarded(avatar, "the socket of " + part.name, [&] { at = part.type->socket(avatar.object, part.values); });
    std::lock_guard lock(Get().mutex);
    part.socket = std::move(at);
  }
}

Transform PlaceOf(const Avatar& avatar) {
  std::lock_guard lock(Get().mutex);
  return avatar.at;
}

// Fires one of a part's events, with its id first and then `more`.
void FirePart(const Avatar& avatar, const Part& part, const Event& event, std::span<const Value> more = {}) {
  if (!event.HasListeners()) return;
  std::vector<Value> args{Value(static_cast<int64_t>(part.id))};
  args.insert(args.end(), more.begin(), more.end());
  Guarded(avatar, "the " + event.name() + " event of " + part.name, [&] { event.Fire(std::span<const Value>(args)); });
}

void Forget(uint32_t id);

void Detach(Avatar& avatar) {
  const std::vector<Transform> world = PartPlaces(avatar, PlaceOf(avatar));
  for (size_t i = avatar.parts.size(); i-- > 0;) RunPart(avatar, i, world, 0.0, avatar.parts[i].type->detach, "detach");
  // The parts are gone for good: whoever keeps something for each (a component class graph's own table) is told.
  {
    std::lock_guard lock(Get().mutex);
    for (const Part& part : avatar.parts) Get().parts.erase(part.id);
  }
  for (const Part& part : avatar.parts) Forget(part.id);
}

// A part by its own id, while its avatar is there: its avatar and its index.
std::pair<std::shared_ptr<Avatar>, size_t> PartById(uint32_t id) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const auto found = registry.parts.find(id);
  if (found == registry.parts.end()) return {};
  std::shared_ptr<Avatar> avatar = found->second.first.lock();
  if (!avatar || avatar->removed || found->second.second >= avatar->parts.size()) return {};
  return {avatar, found->second.second};
}

// Detaches a taken avatar's parts and removes its backing.
void Dispose(Avatar& avatar) {
  Detach(avatar);
  Guarded(avatar, "removing its backing", [&] { avatar.backing->remove(avatar.handle); });
}

// Fires one of its events, with its id first and then `more`. A listener that throws is logged.
void Fire(const Avatar& avatar, const Event& event, std::span<const Value> more = {}) {
  if (!event.HasListeners()) return;
  std::vector<Value> args{Value(static_cast<int64_t>(avatar.id))};
  args.insert(args.end(), more.begin(), more.end());
  Guarded(avatar, "its " + event.name() + " event", [&] { event.Fire(std::span<const Value>(args)); });
}

// Starts an avatar's leaving: its removed event, then its components' detached events, last first, fired while it's
// still there to be read. False when it has started already, as for a remove from inside its own removed event.
bool StartLeaving(Avatar& avatar) {
  {
    std::lock_guard lock(Get().mutex);
    if (avatar.leaving) return false;
    avatar.leaving = true;
  }
  Fire(avatar, Events().removed);
  for (size_t i = avatar.parts.size(); i-- > 0;) FirePart(avatar, avatar.parts[i], Events().detached);
  return true;
}

// Tells whoever keeps something for each avatar that this one is gone for good.
void Forget(uint32_t id) {
  std::function<void(uint32_t)> gone;
  {
    std::lock_guard lock(Get().mutex);
    gone = Get().gone;
  }
  if (gone) gone(id);
}

// Registers a made or adopted avatar and gives its parts their ids, then attaches its parts and fires their attached
// events and its spawned event. Its id.
uint32_t Start(const std::shared_ptr<Avatar>& avatar, const Transform& at) {
  if (avatar->backing->object) Guarded(*avatar, "its object", [&] { avatar->object = avatar->backing->object(avatar->handle); });
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    avatar->id = registry.next_id++;
    for (size_t i = 0; i < avatar->parts.size(); ++i) {
      avatar->parts[i].id = registry.next_id++;
      registry.parts[avatar->parts[i].id] = {avatar, i};
    }
    registry.avatars.push_back(avatar);
  }
  FindSockets(*avatar);
  const std::vector<Transform> world = PartPlaces(*avatar, at);
  for (size_t i = 0; i < avatar->parts.size() && !avatar->removed; ++i) RunPart(*avatar, i, world, 0.0, avatar->parts[i].type->attach, "attach");
  for (size_t i = 0; i < avatar->parts.size() && !avatar->removed; ++i) FirePart(*avatar, avatar->parts[i], Events().attached);
  if (!avatar->removed) Fire(*avatar, Events().spawned);
  return avatar->id;
}

}  // namespace

uint32_t SpawnAvatar(std::string_view path, const Transform& at, std::string* why) {
  const std::optional<Class> found = FindClass(path);
  const std::string backing_path = found ? BackingOf(found->path) : std::string();
  if (!found || backing_path.empty()) {
    if (why) *why = found ? found->path + " isn't an avatar class: nothing gives it a backing" : "there's no class " + std::string(path);
    return 0;
  }
  auto avatar = std::make_shared<Avatar>();
  avatar->path = found->path;
  avatar->backing = FindBacking(backing_path);
  avatar->at = at;
  avatar->properties = Properties(found->path);
  if (!avatar->backing) {
    if (why) *why = "the game has no backing " + backing_path;
    return 0;
  }
  AddParts(ComponentsOf(found->path), -1, avatar->parts);
  try {
    avatar->handle = avatar->backing->make(at, ValuesOf(avatar->properties));
  } catch (const std::exception& error) {
    if (why) *why = error.what();
    return 0;
  }
  if (avatar->handle == 0) {
    if (why) *why = "its backing " + backing_path + " couldn't be made";
    return 0;
  }
  return Start(avatar, at);
}

std::optional<AvatarValues> ClassValues(std::string_view path) {
  const std::optional<Class> found = FindClass(path);
  if (!found) return std::nullopt;
  return ValuesOf(Properties(found->path));
}

uint32_t AdoptAvatar(std::string_view path, std::shared_ptr<const BackingDecl> backing, uint64_t handle, const std::vector<Component>& components, std::string* why) {
  auto avatar = std::make_shared<Avatar>();
  avatar->path = std::string(path);
  avatar->backing = std::move(backing);
  avatar->handle = handle;
  avatar->adopted = true;
  avatar->properties = Properties(path);
  Transform at;
  bool there = false;
  if (!Guarded(*avatar, "where it is", [&] { there = avatar->backing->where(handle, at); }) || !there) {
    if (why) *why = "the object isn't in the world";
    return 0;
  }
  avatar->at = at;
  AddParts(components, -1, avatar->parts);
  return Start(avatar, at);
}

bool RemoveAvatar(uint32_t id) {
  Registry& registry = Get();
  std::shared_ptr<Avatar> avatar;
  {
    std::lock_guard lock(registry.mutex);
    avatar = registry.Find(id);
  }
  if (!avatar || !StartLeaving(*avatar)) return false;
  {
    std::lock_guard lock(registry.mutex);
    // A reload while its event ran took it already, to dispose of on the next tick.
    if (!registry.Take(id)) return true;
  }
  Dispose(*avatar);
  Forget(id);
  return true;
}

void RemoveAllAvatars() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const auto kept = std::stable_partition(registry.avatars.begin(), registry.avatars.end(), [](const auto& avatar) { return avatar->saved || avatar->adopted; });
  for (auto it = kept; it != registry.avatars.end(); ++it) (*it)->removed = true;
  registry.leaving.insert(registry.leaving.end(), kept, registry.avatars.end());
  registry.avatars.erase(kept, registry.avatars.end());
}

bool MoveAvatar(uint32_t id, const Transform& to, std::string* why) {
  std::shared_ptr<Avatar> avatar;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    avatar = registry.Find(id);
  }
  if (!avatar) {
    if (why) *why = "the avatar is gone";
    return false;
  }
  try {
    avatar->backing->move(avatar->handle, to);
  } catch (const std::exception& error) {
    if (why) *why = error.what();
    return false;
  }
  std::lock_guard lock(Get().mutex);
  avatar->at = to;
  return true;
}

uint32_t AvatarOfBacking(std::string_view backing, uint64_t handle) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const auto made = std::find_if(registry.avatars.begin(), registry.avatars.end(), [&](const auto& avatar) { return avatar->handle == handle && Lower(avatar->backing->path) == Lower(backing); });
  return made != registry.avatars.end() ? (*made)->id : 0;
}

std::optional<AvatarView> FindAvatar(uint32_t id) {
  std::shared_ptr<Avatar> avatar;
  AvatarView view;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    avatar = registry.Find(id);
    if (avatar) view = {.id = avatar->id, .path = avatar->path, .at = avatar->at, .saved = avatar->saved};
  }
  if (!avatar) {
    // A component's: its avatar's view, with its own id, its type as its class and its own place.
    const auto [owner, index] = PartById(id);
    if (!owner) return std::nullopt;
    std::optional<AvatarView> of = FindAvatar(owner->id);
    if (!of) return std::nullopt;
    of->owner = of->id;
    of->id = id;
    of->path = owner->parts[index].type->path;
    of->at = PartPlaces(*owner, of->at)[index];
    of->saved = false;
    return of;
  }
  if (avatar->backing->object) Guarded(*avatar, "its object", [&] { view.object = avatar->backing->object(avatar->handle); });
  return view;
}

std::string ClassOfAvatar(uint32_t id) {
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    if (const std::shared_ptr<Avatar> avatar = registry.Find(id)) return avatar->path;
  }
  const auto [owner, index] = PartById(id);
  return owner ? owner->parts[index].type->path : std::string();
}

std::vector<uint32_t> AvatarsOf(std::string_view path) {
  std::vector<std::pair<uint32_t, std::string>> all;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    for (const auto& avatar : registry.avatars) all.emplace_back(avatar->id, avatar->path);
  }
  std::vector<uint32_t> ids;
  for (const auto& [id, of] : all) {
    if (path.empty() || IsA(of, path)) ids.push_back(id);
  }
  return ids;
}

uint32_t AvatarOfObject(const Object& object) {
  if (!object) return 0;
  std::vector<std::shared_ptr<Avatar>> all;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    all = registry.avatars;
  }
  for (const auto& avatar : all) {
    if (!avatar->backing->object) continue;
    Object backing;
    if (Guarded(*avatar, "its object", [&] { backing = avatar->backing->object(avatar->handle); }) && backing.address == object.address && backing.type == object.type) return avatar->id;
  }
  return 0;
}

std::optional<nlohmann::json> AvatarValue(uint32_t id, std::string_view property) {
  if (const auto [owner, index] = PartById(id); owner) return ComponentValue(owner->id, owner->parts[index].name, property);
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const std::shared_ptr<Avatar> avatar = registry.Find(id);
  if (!avatar) return std::nullopt;
  for (const Property& known : avatar->properties) {
    if (Lower(known.name) == Lower(property)) return known.value;
  }
  return std::nullopt;
}

bool SetAvatarValue(uint32_t id, std::string_view property, const nlohmann::json& value, std::string* why) {
  if (const auto [owner, index] = PartById(id); owner) return SetComponentValue(owner->id, owner->parts[index].name, property, value, why);
  std::shared_ptr<Avatar> avatar;
  AvatarValues values;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    avatar = registry.Find(id);
    if (!avatar) {
      if (why) *why = "the avatar is gone";
      return false;
    }
    const auto known = std::find_if(avatar->properties.begin(), avatar->properties.end(), [property](const Property& at) { return Lower(at.name) == Lower(property); });
    if (known == avatar->properties.end()) {
      if (why) *why = avatar->path + " has no property " + std::string(property);
      return false;
    }
    nlohmann::json fitted;
    if (!FitValue(LoadedTypes(), known->type, value, &fitted, why)) return false;
    known->value = std::move(fitted);
    values = ValuesOf(avatar->properties);
  }
  // Outside the lock: the backing calls into the game.
  if (avatar->backing->apply) Guarded(*avatar, "showing its values", [&] { avatar->backing->apply(avatar->handle, values); });
  return true;
}

namespace {

// A live avatar and one of its parts by name, or nulls with `why`.
std::pair<std::shared_ptr<Avatar>, Part*> FindPart(uint32_t id, std::string_view component, std::string* why) {
  std::shared_ptr<Avatar> avatar;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    avatar = registry.Find(id);
  }
  if (!avatar || avatar->removed) {
    if (why) *why = "the avatar is gone";
    return {};
  }
  for (Part& part : avatar->parts) {
    if (Same(part.name, component)) return {avatar, &part};
  }
  if (why) *why = avatar->path + " has no component " + std::string(component);
  return {};
}

const Property* PartProperty(const Part& part, std::string_view property) {
  for (const Property& known : part.type->properties) {
    if (Same(known.name, property)) return &known;
  }
  return nullptr;
}

}  // namespace

std::string ComponentTypeOf(uint32_t id, std::string_view component) {
  const auto [avatar, part] = FindPart(id, component, nullptr);
  return part ? part->type->path : std::string();
}

std::optional<nlohmann::json> ComponentValue(uint32_t id, std::string_view component, std::string_view property) {
  const auto [avatar, part] = FindPart(id, component, nullptr);
  const Property* known = part ? PartProperty(*part, property) : nullptr;
  if (!known) return std::nullopt;
  return part->set.value(known->name, known->value);
}

bool SetComponentValue(uint32_t id, std::string_view component, std::string_view property, const nlohmann::json& value, std::string* why) {
  const auto [avatar, part] = FindPart(id, component, why);
  if (!part) return false;
  const Property* known = PartProperty(*part, property);
  if (!known) {
    if (why) *why = "a " + part->type->path + " has no property " + std::string(property);
    return false;
  }
  nlohmann::json fitted;
  if (!FitValue(LoadedTypes(), known->type, value, &fitted, why)) return false;
  part->set[known->name] = std::move(fitted);
  part->values.clear();
  for (const Property& each : part->type->properties) PutValue(part->values, each.name, each.type, part->set.value(each.name, each.value));
  const size_t index = static_cast<size_t>(part - avatar->parts.data());
  const std::vector<Transform> world = PartPlaces(*avatar, PlaceOf(*avatar));
  if (part->type->apply) {
    RunPart(*avatar, index, world, 0.0, part->type->apply, "apply");
    return true;
  }
  // Without an apply of its own: as new, with the new values.
  RunPart(*avatar, index, world, 0.0, part->type->detach, "detach");
  avatar->parts[index].state.reset();
  avatar->parts[index].ticking = true;
  RunPart(*avatar, index, world, 0.0, avatar->parts[index].type->attach, "attach");
  return true;
}

bool WentWithItsWorld(uint32_t id) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  return registry.went_with_world.contains(id);
}

bool SetAvatarSaved(uint32_t id, bool saved) {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  const std::shared_ptr<Avatar> avatar = registry.Find(id);
  // An adopted object is the game's to save.
  if (!avatar || avatar->adopted) return false;
  avatar->saved = saved;
  return true;
}

std::vector<SavedAvatar> SavedAvatars() {
  struct Held {
    std::string path;
    Transform at;
    std::vector<Property> properties;
  };
  std::vector<Held> held;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    for (const auto& avatar : registry.avatars) {
      if (avatar->saved) held.push_back({avatar->path, avatar->at, avatar->properties});
    }
  }
  // Outside the lock: the class's defaults come from the class registry.
  std::vector<SavedAvatar> saved;
  saved.reserve(held.size());
  for (const Held& avatar : held) {
    SavedAvatar record{.path = avatar.path, .at = avatar.at};
    const std::vector<Property> defaults = Properties(avatar.path);
    for (const Property& property : avatar.properties) {
      const auto by_class = std::find_if(defaults.begin(), defaults.end(), [&property](const Property& known) { return known.name == property.name; });
      if (by_class == defaults.end() || by_class->value != property.value) record.values[property.name] = property.value;
    }
    saved.push_back(std::move(record));
  }
  return saved;
}

void OnAvatarGone(std::function<void(uint32_t id)> listener) {
  std::lock_guard lock(Get().mutex);
  Get().gone = std::move(listener);
}

void AnnounceAvatars() {
  Registry& registry = Get();
  std::lock_guard lock(registry.mutex);
  registry.announce.clear();
  for (const auto& avatar : registry.avatars) registry.announce.push_back(avatar->id);
}

void TickAvatars(double seconds) {
  std::vector<std::shared_ptr<Avatar>> all;
  std::vector<std::shared_ptr<Avatar>> leaving;
  std::vector<uint32_t> announce;
  {
    Registry& registry = Get();
    std::lock_guard lock(registry.mutex);
    all = registry.avatars;
    leaving.swap(registry.leaving);
    announce.swap(registry.announce);
  }
  for (auto it = leaving.rbegin(); it != leaving.rend(); ++it) {
    Dispose(**it);
    Forget((*it)->id);
  }
  // Announced as spawning is: its components' attached first, then its spawned.
  for (const auto& avatar : all) {
    if (avatar->removed || std::find(announce.begin(), announce.end(), avatar->id) == announce.end()) continue;
    for (size_t i = 0; i < avatar->parts.size() && !avatar->removed; ++i) FirePart(*avatar, avatar->parts[i], Events().attached);
    if (!avatar->removed) Fire(*avatar, Events().spawned);
  }
  const Value elapsed[] = {Value(seconds)};
  for (const auto& avatar : all) {
    Transform now;
    bool there = false;
    if (!Guarded(*avatar, "where it is", [&] { there = avatar->backing->where(avatar->handle, now); })) there = false;
    if (!there) {
      // Gone with its world: its removed event, then its parts go, and the backing is the game's to clean up.
      if (!StartLeaving(*avatar)) continue;
      {
        Registry& registry = Get();
        std::lock_guard lock(registry.mutex);
        if (!registry.Take(avatar->id)) continue;
        registry.went_with_world.insert(avatar->id);
      }
      Detach(*avatar);
      Forget(avatar->id);
      continue;
    }
    {
      std::lock_guard lock(Get().mutex);
      if (avatar->removed) continue;
      avatar->at = now;
    }
    FindSockets(*avatar);
    const std::vector<Transform> world = PartPlaces(*avatar, now);
    for (size_t i = 0; i < avatar->parts.size() && !avatar->removed; ++i) {
      if (avatar->parts[i].ticking) RunPart(*avatar, i, world, seconds, avatar->parts[i].type->tick, "tick");
      if (!avatar->removed) FirePart(*avatar, avatar->parts[i], Events().part_tick, elapsed);
    }
    if (!avatar->removed) Fire(*avatar, Events().tick, elapsed);
  }
}

}  // namespace rexfabric::content
