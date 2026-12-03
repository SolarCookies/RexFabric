// The classes RexFabric knows: Object, the game's (rexfabric/content.h) and the mods' class assets, loaded from each
// mod's content folder (docs/content_and_classes.md). Written at Start and on a reload, read from any thread.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>
#include <rexfabric/content.h>

#include "../mods.h"
#include "components.h"
#include "values.h"

namespace rexfabric::content {

struct Class {
  std::string path;     // "Object", "TiP/Decor", "MyMod/Garden/Decor_Rock_1"
  std::string parent;   // empty only for Object
  std::string mod;      // the mod folder of a mod's class; empty for RexFabric's and the game's
  std::string help;
  std::string type;  // the game type it stands for (rexfabric/content.h), empty for none
  ClassTest test;    // which objects of its type are one of it, for a game class without a type of its own
  std::filesystem::path file;
  std::vector<Property> properties;  // the ones it adds
  nlohmann::json defaults = nlohmann::json::object();  // the inherited ones it changes
  // A mod's avatar class's: the backing it names, empty to keep its parent's, and the components it adds.
  std::string backing;
  std::vector<Component> components;
  // A game class's: the game events its avatars' class graphs can start with (ClassDecl::events), and the rings its
  // avatars show in the viewport (ClassDecl::rings).
  std::vector<ClassEventDecl> events;
  std::function<std::vector<ViewportRing>(const AvatarValues&)> rings;
};

// Loads every enum, struct, table and class asset of these mods (the ones that can load, in load order), after
// dropping the ones loaded before: the enums and structs first (types.h), then the tables (tables.h), as the tables'
// rows and the classes' properties use them. Problems are logged and the asset skipped.
void LoadModContent(const std::vector<ModInfo>& mods);

// The folder of a mod whose content loaded, by its folder name; none for one that didn't.
std::optional<std::filesystem::path> LoadedModDir(std::string_view folder);

// A class by its path, ignoring case; null for none.
std::optional<Class> FindClass(std::string_view path);
// Every class's path: Object, the game's, then the mods' in load order.
std::vector<std::string> ClassPaths();
// Whether `path` is `base` or comes from it.
bool IsA(std::string_view path, std::string_view base);
// The class and each class it comes from, nearest first, by path; empty for no class.
std::vector<std::string> AncestryOf(std::string_view path);
// Every property the class has, its ancestors' first, each with the class's value for it.
std::vector<Property> Properties(std::string_view path);
// The class's value of a property, from itself or the nearest ancestor that sets it; none for an unknown property.
std::optional<nlohmann::json> Default(std::string_view path, std::string_view property);
// Avatars (docs/content_and_classes.md, Avatars). The backing an avatar of a class is made with: its own, its nearest
// mod ancestor's, or the first the game declared for its nearest game class. Empty for a class that can't be spawned:
// a game class, or one with no backing above it.
std::string BackingOf(std::string_view path);
// Every component an avatar of the class has: its ancestors' first, each class's as its tree.
std::vector<Component> ComponentsOf(std::string_view path);
// The classes the mod `from` may spawn avatars of, as MayReference allows.
std::vector<std::string> AvatarClassPaths(std::string_view from);

// Class graphs (docs/content_and_classes.md, Class graphs). The game events an avatar of the class can start its class
// graph with (ClassDecl::events), its ancestors' first; RexFabric's own (content.h, kAvatarSpawned) aren't among them.
std::vector<ClassEventDecl> ClassEventsOf(std::string_view path);
// A game event some game class declares for its avatars: the class and its declaration; none for any other event.
struct DeclaredClassEvent {
  std::string for_class;
  ClassEventDecl decl;
};
std::optional<DeclaredClassEvent> FindClassEvent(std::string_view event);
// Whether an event is fired with an avatar's id first, which Lua gets as the avatar: RexFabric's own avatar events, and
// every class event a game class declares.
bool IsAvatarEvent(std::string_view event);
// Whether an event is one of RexFabric's own of components (content.h, kComponentAttached), fired with a component's id.
bool IsComponentEvent(std::string_view event);
// Whether a class is a component type or a component class: below Component (content.h, kComponentClass).
bool IsComponentClass(std::string_view path);

// Whether the mod `from` may use what `path` names: a path of RexFabric or the game, of `from` itself, or of a mod
// it depends on. `from` empty (the game, a native caller) may use anything. Otherwise `why` says which dependency
// is missing.
bool MayReference(std::string_view from, std::string_view path, std::string* why);

// Object types, as graphs and Lua name them: a game type ("tip.Avatar") or a class's path ("TiP/Pinata",
// "MyMod/Rocks/Rock"). A game type and the class standing for it are the same type.
//
// The game type a class's objects are: its own, or its nearest ancestor's. Empty for none, and for no class.
std::string TypeOfClass(std::string_view path);
// Whether `name` is a type: a game type, or a class.
bool IsType(std::string_view name);
// Whether every `from` is a `to`: the same type, or one below it.
bool TypeIsA(std::string_view from, std::string_view to);
// Every type a mod may use, for a type picker: the game types, then the classes that aren't one of them, Object left
// out. `from` as in MayReference.
std::vector<std::string> TypeNames(std::string_view from);
// Whether an object of the class's type (TypeOfClass) is one of the class: it passes the tests of the classes on the
// way down from the type. A mod's class has no objects until mods can spawn them, so for one this is false. A test
// may throw, as the game's functions do, to refuse.
bool IsOfClass(std::string_view path, const Object& object);

}  // namespace rexfabric::content
