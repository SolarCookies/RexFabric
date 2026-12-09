// Content: the classes a game declares and the ones mods make as assets in their content folders
// (docs/content_and_classes.md). Every class comes from Object; a class names its parent and keeps only the
// properties it adds and the defaults it changes.
//
// A game class can stand for one of the game's types (rexfabric::Namespace::Type), so the class and the type are one
// thing to graphs and Lua: what the type's objects are, and where they sit in the hierarchy. A class below it without
// a type of its own says which of the type's objects are one of it.
//
//   rexfabric::content::DeclareClass({.path = "TiP/Object", .type = "tip.Object", .help = "Any of the game's objects"});
//   rexfabric::content::DeclareClass({.path = "TiP/Avatar", .parent = "TiP/Object", .type = "tip.Avatar"});
//   rexfabric::content::DeclareClass({.path = "TiP/Pinata", .parent = "TiP/Avatar", .test = IsPinata});
//
// Properties can also hold the game's enums and structs, and arrays and maps of any of their types:
//
//   rexfabric::content::DeclareStruct({.path = "TiP/TagRequirement", .fields = {{.name = "tag", .type = {.type = PropertyType::kInt}}, {.name = "requirement", .type = {.type = PropertyType::kEnum, .of = "tip.Requirement"}}}});

#pragma once

#include <any>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <rexfabric/game_api.h>

namespace rexfabric::content {

// What a property holds. An asset property is a path to another asset ("MyMod/Thumbs/Rock"), or empty for none; an
// enum property one of an enum's values, by name; a struct property a value of each of the struct's fields.
enum class PropertyType { kBool, kInt, kFloat, kString, kText, kAsset, kEnum, kStruct };

// One value, an ordered list of them, or values each under a key.
enum class Container { kSingle, kArray, kMap };

// A property's or a struct field's type: a property type, in a container.
struct ValueType {
  PropertyType type = PropertyType::kInt;
  // What the type names. kEnum: the enum, a game's by its Lua name ("tip.Weather") or a mod's by its path; kStruct:
  // the struct; kAsset: the class the asset must be, empty for any; kString: a data table whose row names it's one of
  // ("TiP/Effects", the game's effects), which the editor offers to pick from, empty for any string.
  std::string of;
  Container container = Container::kSingle;
  // A map's keys: bool, int, string, an enum or an asset, with what that names.
  PropertyType key = PropertyType::kString;
  std::string key_of;

  bool operator==(const ValueType&) const = default;
};

// A property's value, as a game gives one: none (an empty asset, or a container's or struct's empty value), or a value
// of its type. An enum value is its name.
using PropertyValue = std::variant<std::monostate, bool, int64_t, double, std::string>;

struct PropertyDecl {
  std::string name;
  ValueType type;
  PropertyValue value;
  std::string help;
};

// Whether an object of the class's type is one of the class: is this avatar a pinata. It gets the object as the type
// holds it, on the thread the mod asking runs on.
using ClassTest = std::function<bool(const Object& object)>;

// A game event an avatar class's graph can start with (ClassDecl::events; docs/content_and_classes.md, Class graphs):
// the game fires it for one avatar, its Args naming the avatar first ("tip.avatar_interacted(avatar, button)"), and the
// graph of the avatar's class runs it for that avatar as Self. The game fires it with the avatar's id first, as an
// int64 (ComponentContext::avatar; AvatarOfBacking finds it from a backing's handle). Lua gets that value as the avatar
// itself, in a class graph and in a plain rex.on alike; fired with an id no avatar has now, it reaches no Lua at all.
struct ClassEventDecl {
  std::string event;  // its full name ("tip.avatar_interacted")
  std::string title;  // its node's title on a class graph ("On Interact"); the event's own when empty
};

// An avatar's property values, as its backing and components see them: every property of its class, by name, as the
// avatar has it. A value no PropertyValue holds (an array, a map, a struct) is none under its name, and its parts are
// each under the name with a dot and the part: a list's elements by index ("points.0"), a map's entries by key
// ("prompts.A", a key that isn't a string by its JSON), a struct's fields by name ("tint.r"), a struct's own fields the
// same way again. An enum's value is its value's name.
using AvatarValues = std::map<std::string, PropertyValue>;

// A ring the Avatar editor's viewport draws on the ground round the avatar (ClassDecl::rings): its radius in the
// avatar's units, its colour (RGBA, 0 to 1) and what it's labelled with.
struct ViewportRing {
  double radius = 0.0;
  std::array<float, 4> colour{1.0f, 1.0f, 1.0f, 1.0f};
  std::string label;
};

struct ClassDecl {
  // Under a path of the game's own ("TiP/Pinata").
  std::string path;
  // "Object" or a class declared before it.
  std::string parent = "Object";
  std::string help;
  // The game type the class stands for, by full name ("tip.Avatar"). Empty: its objects are of its parent's type.
  std::string type;
  // For a class without a type of its own, which of its type's objects are one of it. Unset: every one of them that is
  // one of its parent.
  ClassTest test;
  std::vector<PropertyDecl> properties;
  // Game events its avatars' class graphs can start with, beside RexFabric's own (spawned, ticked, removed); a class
  // has its ancestors' too. Each is declared with Namespace::Event, its Args naming the avatar first.
  std::vector<ClassEventDecl> events;
  // Rings on the ground round an avatar of the class in the Avatar editor's viewport, from its values as the editor has
  // them: how far something of it reaches (a radius, a range). A class has its ancestors' too.
  std::function<std::vector<ViewportRing>(const AvatarValues& values)> rings;
};

// The rings of a class's avatars with these values: its own game classes' and its ancestors', the nearest first.
std::vector<ViewportRing> RingsOf(std::string_view class_path, const AvatarValues& values);

// Declares one of the game's classes. Before rexfabric::Start, after the types it names; false (logged) for a bad
// name, a taken path, an unknown parent or an unknown type.
bool DeclareClass(ClassDecl decl);

// A struct of the game's: a named set of typed fields, each with a default, which mods use as they use their own
// structs and can't change. The game's enums are the ones it declares through its API (Namespace::Enum), named as
// Lua names them ("tip.Weather").
struct StructDecl {
  // Under a path of the game's own ("TiP/TagRequirement").
  std::string path;
  std::string help;
  std::vector<PropertyDecl> fields;
};

// Declares one of the game's structs. Before rexfabric::Start, after the enums and structs its fields name; false
// (logged) for a bad name, a taken path or a field of a type that isn't there.
bool DeclareStruct(StructDecl decl);

// RexFabric's own struct of a colour in linear light, the sRGB curve undone (r, g, b and a, each 0 to 1 for a colour in
// range), which the node editor's colour nodes give and take (Math/Colour). Declared by rexfabric::Start.
inline constexpr std::string_view kLinearColourStruct = "RexFabric/LinearColour";

// A language the game's texts come in: its code, as its files name it ("french"), and its name as the player reads it.
struct LanguageDecl {
  std::string code;
  std::string name;
};

// Declares the game's languages, the first being the one a mod writes in when it doesn't say, and how to tell which one
// the game shows now (from any thread; empty when it can't say yet). Mods' texts translate into it
// (docs/content_and_classes.md, Localisation). Before rexfabric::Start.
void DeclareLanguages(std::vector<LanguageDecl> languages, std::function<std::string()> current);

// One of the game's own texts (docs/content_and_classes.md, The game's texts).
struct GameText {
  // How the game finds it, the same in every language: what a language asset keys its text by.
  std::string id;
  // Its name, where the game's API knows one; empty where it doesn't.
  std::string label;
  // As the language the game shows has it.
  std::string text;
};

// The texts the game keeps together (in Trouble in Paradise, a loctext asset), under the group's name.
struct GameTextGroup {
  std::string name;
  std::vector<GameText> texts;
};

// How a game lets mods change its own texts, with language assets: what its texts are, and how to show the mods'.
struct GameTextsDecl {
  // Lists every text as the language the game shows has it. RexFabric calls it when the texts are first read, and
  // again after GameTextsChanged, on whatever thread reads them. False when it can't now (off the thread the game's
  // data lives on, or before its data is there): the texts stay as they were until the game calls FillGameTexts.
  std::function<bool(std::vector<GameTextGroup>& groups)> list;
  // The mods' texts in place of the game's: by language code, then by text id. Given again whenever they change (mods
  // loaded, a language asset saved), from any thread; a language the game doesn't show now waits until it does.
  std::function<void(std::map<std::string, std::map<std::string, std::string>> texts)> apply;
};

// Declares how mods change the game's texts. Before rexfabric::Start; at most one.
void DeclareGameTexts(GameTextsDecl decl);

// The game's texts changed (a language loaded): they're listed again the next time they're read. Any thread.
void GameTextsChanged();

// Lists the game's texts now, from where its `list` can run; false when it still can't. For a game whose `list`
// refused a reader on another thread.
bool FillGameTexts();

// Builds a game table's rows, one row at a time: Row starts one, and the rest fill its fields. A field left alone is
// its default.
class TableRows {
 public:
  virtual ~TableRows() = default;
  // A row under `name`, which follows the asset name rules and is the table's only row of that name.
  virtual void Row(std::string name) = 0;
  // Sets a field of the row to one value: for a struct field, its fields go in as "field.inner".
  virtual void Set(std::string_view field, PropertyValue value) = 0;
  // Adds a value to an array field.
  virtual void Add(std::string_view field, PropertyValue value) = 0;
  // Puts a value under a key in a map field; for a map of structs, `inner` names the struct's field it sets.
  virtual void Put(std::string_view field, PropertyValue key, PropertyValue value, std::string_view inner = {}) = 0;
};

// A small picture a game shows beside a string in its pickers (TableDecl::icon, StringListDecl::icon): an item's icon.
// None draws a question mark, so a list with pictures reads evenly; pending draws nothing yet (the picture is still
// being read), and the picker asks again next frame.
struct ChoiceIcon {
  enum class Kind { kNone, kPending, kPicture } kind = Kind::kNone;
  uint32_t width = 0;
  uint32_t height = 0;
  std::shared_ptr<const std::vector<uint8_t>> rgba;  // RGBA8, rows top first, tightly packed
  uint64_t version = 0;                              // the same while the pixels are
};

// A data table of the game's (docs/content_and_classes.md, The game's tables): rows of one of its structs, made from
// the game's data rather than a file, which mods read as they read their own tables and can't change.
struct TableDecl {
  // Under a path of the game's own ("TiP/Pinatas").
  std::string path;
  std::string help;
  // The struct each row is, declared before.
  std::string row;
  // Fills the rows as the game is now. RexFabric calls it when the table is read and its rows are out of date (never
  // made, or TableChanged said so), on whatever thread reads it. False when it can't now (off the thread the game's
  // data lives on, or before the data is there): the rows stay as they were until the game calls FillTable.
  std::function<bool(TableRows& rows)> rows;
  // A text or string field of the row struct naming a row as a player knows it ("title": "Sunflower Seed" for the row
  // sunflower), which pickers show in place of the row's name; empty for none.
  std::string label;
  // A row's picture in pickers, by its name; unset for a table without pictures. On the UI thread, for the rows shown.
  std::function<ChoiceIcon(std::string_view row)> icon;
};

// Declares one of the game's tables. Before rexfabric::Start, after its row struct; false (logged) for a bad name, a
// taken path or a struct that isn't there.
bool DeclareTable(TableDecl decl);

// What a game table describes changed (a price set, a requirement moved): its rows are made again the next time it's
// read. Any thread.
void TableChanged(std::string_view path);

// Makes a game table's rows now, from where its `rows` can run; false when it still can't. For a game whose `rows`
// refused a reader on another thread.
bool FillTable(std::string_view path);

// One row of a data table, the game's or a loaded mod's, by its name: its fields as a JSON object in text, every field of
// the table's struct there. None for a table or a row that isn't there, as for a game table whose rows aren't made yet
// (they're made first when they're out of date and the game can make them now). Any thread.
std::optional<std::string> FindTableRow(std::string_view table, std::string_view row);

// A list of strings a game offers for a string to be picked from (docs/content_and_classes.md, String lists): named by a
// kString's ValueType::of as a data table is, its editors' pickers offer its strings in its order. Unlike a table it has
// no rows of a struct, so it can mix what no table holds together (Trouble in Paradise's effects: the mods' FX Emitter
// assets by path first, then the game's effects by name). `list` makes it each time a picker opens, on the UI thread.
struct StringListDecl {
  // Under a path of the game's own ("TiP/AnyEffect").
  std::string path;
  std::string help;
  std::function<std::vector<std::string>()> list;
  // A string's name as a player knows it, which pickers show in place of the string; empty for none. Unset for none.
  // On the UI thread, every frame a field holding one of its strings is drawn, so it reads something made already.
  std::function<std::string(std::string_view value)> label;
  // A string's picture in pickers; unset for a list without pictures. On the UI thread, for the strings shown.
  std::function<ChoiceIcon(std::string_view value)> icon;
};

// Declares one of the game's string lists. Before rexfabric::Start; false (logged) for a bad path, a taken one (a
// table's, class's or struct's too) or no list.
bool DeclareStringList(StringListDecl decl);

// What a string of ValueType::of `of` is picked from: a string list's strings, or a table's row names; empty for
// neither. Any thread, though a string list is made on the thread asking.
std::vector<std::string> StringChoices(std::string_view of);

// A string to pick, with its name as a player knows it (TableDecl::label, StringListDecl::label), empty for none.
struct StringChoice {
  std::string value;
  std::string label;
};

// StringChoices with their labels.
std::vector<StringChoice> LabelledStringChoices(std::string_view of);

// The label of one string of `of`, empty when it has none or isn't one of them.
std::string StringChoiceLabel(std::string_view of, std::string_view value);

// Whether the strings of `of` have pictures, and one string's. On the UI thread.
bool HasChoiceIcons(std::string_view of);
ChoiceIcon StringChoiceIcon(std::string_view of, std::string_view value);

// Where something is: a position, a rotation (pitch, yaw and roll, in degrees, turned yaw first, then pitch, then
// roll) and a scale, in the game's units and axes, y up.
struct Transform {
  std::array<double, 3> position{0.0, 0.0, 0.0};
  std::array<double, 3> rotation{0.0, 0.0, 0.0};
  std::array<double, 3> scale{1.0, 1.0, 1.0};
  bool operator==(const Transform&) const = default;
};

// A transform as a 4 x 4 matrix of row vectors (ImGuizmo's layout, and the game's): the x, y and z axes scaled, then the
// position, as the editors place things.
std::array<float, 16> MatrixOf(const Transform& transform);
// A matrix of MatrixOf's layout as a transform, its axes' lengths as the scale.
Transform TransformOf(const std::array<float, 16>& matrix);
// Where something at `local` is in the world, when what it's on is at `parent`.
Transform Compose(const Transform& parent, const Transform& local);


// What the game makes in the world for an avatar of a mod's class (docs/content_and_classes.md, Avatars): a backing
// is offered to the mod classes whose nearest game class is `for_class`, the first one declared for a class being the
// one its mod classes get when they name none. Every function runs on the thread the avatar is spawned and ticked on,
// the game's, and any may throw to refuse, with the reason as its message.
struct BackingDecl {
  // Under a path of the game's own ("TiP/Place").
  std::string path;
  std::string help;
  // The game class it's for ("TiP/Avatar").
  std::string for_class;
  // Makes it where `at` says, as the avatar's values say; its handle, never 0.
  std::function<uint64_t(const Transform& at, const AvatarValues& values)> make;
  // Where it is now, into `at`; false once it's gone from the world (its world went, the game removed it).
  std::function<bool(uint64_t handle, Transform& at)> where;
  std::function<void(uint64_t handle, const Transform& to)> move;
  std::function<void(uint64_t handle)> remove;
  // The game's object it is, for a backing that makes one; unset, or none, for one that's only a place.
  std::function<Object(uint64_t handle)> object;
  // One of the avatar's values was set on it: the backing shows them as they are now. Unset for a backing that only
  // reads them as it's made.
  std::function<void(uint64_t handle, const AvatarValues& values)> apply;
};

// Declares one of the game's backings. Before rexfabric::Start, after the class it's for; false (logged) for a bad
// path, a taken one, an unknown class or a missing function.
bool DeclareBacking(BackingDecl decl);

// Avatar patches (docs/content_and_classes.md, Avatar patches): a mod's components put on the game's own objects,
// which RexFabric adopts as avatars without making or removing anything of the game's. The game declares what a patch
// can target, a kind of key its objects have ("tag": an object's tag's name), and says when an object with keys of
// that kind enters the world and leaves it. Each loaded patch naming one of an object's keys gives it an avatar of its
// own, of the target's game class, with the patch's components; those avatars go when the object does.
// How a viewport's thumbnail is taken: the camera's yaw (0 in front, 90 from the side) and pitch in degrees, its zoom
// (1 for the game's framing), and how long it plays first, in seconds.
struct ViewportFraming {
  double yaw = 25.0;
  double pitch = 12.0;
  double zoom = 1.0;
  double seconds = 1.0;
};

struct AssetViewportScene;

struct PatchTargetDecl {
  // What a patch's file names it by ("tag").
  std::string kind;
  std::string help;
  // The game class the objects are ("TiP/Avatar"): the class of the avatars adopting them.
  std::string for_class;
  // Every key there is, for the patch editor's picker.
  std::function<std::vector<std::string>()> keys;
  // Where the object is now, into `at`; false once it's gone from the world.
  std::function<bool(const Object& object, Transform& at)> where;
  // Optional: what one of the objects a patch names looks like, for the patch editor's viewport, given the patch's keys
  // as its editor has them (a pinata wearing the pattern a pattern patch names). The patch's components are shown on
  // it as a class's are, movable there, and its parts (`AssetViewportScene::parts`) shown as an asset viewport shows
  // them, without any patch's components. May throw to say why there's nothing to show. On the UI thread, whenever the
  // keys change. Unset for no viewport.
  std::function<AssetViewportScene(const std::vector<std::string>& keys)> preview;
  // Optional: each patch's thumbnail in the content browser is a picture of its components on what this looks like for
  // its keys as saved (unset: `preview`), framed so. Made again when the patch's file or that scene changes (so a scene
  // whose values hold what it's made of, a pattern's fields, follows it). Unset for patches with the icon.
  std::optional<ViewportFraming> thumbnail;
  std::function<AssetViewportScene(const std::vector<std::string>& keys)> thumbnail_preview;
};

// Declares one. Before rexfabric::Start; false (logged) for a taken kind, an unknown class or a missing function.
bool DeclarePatchTarget(PatchTargetDecl decl);
// The kinds the game declared, in order.
std::vector<std::string> PatchTargetKinds();
// One of the game's objects is in the world with these keys of a target's kind: the patches naming one of them adopt it
// on the next tick. Saying it again with other keys adopts it again as they say; with none, that kind's patches come
// off it. An object has keys of each kind on their own: a pinata by its tag, and by the pattern it wears, keeps both
// kinds' patches. Any thread.
//
// With `values`, the object's own values for its patches' exposed properties (PatchExposedProperties), each JSON text by
// its key ("MyMod/FirePatch/Fire/colour"), in place of the patch's: a pinata's palette's colour for its fire. Saying it
// again with other values adopts it again.
void ObjectEntered(std::string_view kind, const Object& object, std::vector<std::string> keys, std::map<std::string, std::string> values = {});

// A property of a component of a loaded avatar patch marked Exposed in its editor: what else may set it for each object
// the patch adopts (ObjectEntered's `values`).
struct ExposedProperty {
  std::string key;        // the patch, the component and the property: "MyMod/FirePatch/Fire/colour"
  std::string patch;      // the patch's path
  std::string component;  // the component's name
  std::string name;       // the property's
  ValueType type;
  std::string value;      // its value in the patch (its type's default where the patch sets none), JSON text
  std::string help;
};
// Every exposed property of the loaded patches of `kind` naming one of `keys`, the patches in load order, each one's
// components in order. Any thread.
std::vector<ExposedProperty> PatchExposedProperties(std::string_view kind, const std::vector<std::string>& keys);
// Sets an exposed property on the components the patches of `kind` put on one object, on that object alone and as it
// is now (the component's apply shows it, or it's attached again): a value that changes while it's adopted (a palette's
// graph fading a fire's colour). `key` is the property's ("MyMod/FirePatch/Fire/colour"), or without the patch
// ("Fire/colour") for the first of its patches with that component. `value` is JSON text, or plain text for a string
// ("#FF4020"). False, with `why`, for an object no such patch has adopted, a component it doesn't have, a property that
// isn't exposed or a value that doesn't fit. On the thread avatars tick on.
bool SetExposedValue(std::string_view kind, const Object& object, std::string_view key, std::string_view value, std::string* why = nullptr);
// It's leaving the world: its patches' avatars of every kind go at once, their components detached while the object can
// still be read. On the thread avatars tick on; from any other thread they go on the next tick, as `where` finds it
// gone.
void ObjectLeft(const Object& object);

// Avatars for the game (docs/content_and_classes.md, Avatars): what a game's own code needs to turn its objects into
// mods' avatars and back, as its tinker does (DeTiP's docs/modding.md, Tinker). Spawning, removing and saving are for
// the thread the avatars tick on; the rest any thread.
//
// Spawns an avatar of the class at `at`; its id, or 0 with `why`: a class that isn't an avatar class, or a backing or
// component that refused.
uint32_t SpawnAvatar(std::string_view path, const Transform& at, std::string* why);
// Removes it, its removed event fired, its components detached and its backing removed; false for one that isn't there.
bool RemoveAvatar(uint32_t id);
// Whether the avatar is saved with its world (WorldSaveData): spawned again where it was when the world it's in loads
// from the game's save. False for one that isn't there, and for an adopted one (an avatar patch's).
bool SetAvatarSaved(uint32_t id, bool saved);
// The avatar whose backing is the game's object, or 0.
uint32_t AvatarOfObject(const Object& object);
// The class of an avatar that's there (removed or gone with its world, it isn't), or empty. For a component's id, its
// type (a component class or the game's type).
std::string ClassOfAvatar(uint32_t id);
// Whether the class `path` is `base` or comes from it, ignoring case.
bool IsA(std::string_view path, std::string_view base);
// The values an avatar of the class is made with: each of its properties as the class and those above it set it, as its
// backing's `make` is given them. None for a class that isn't there. Any thread.
std::optional<AvatarValues> ClassValues(std::string_view path);

// The id of the avatar a backing made: the backing's path and the handle its `make` gave. 0 for none (never made, or
// that avatar removed since). Any thread. A game fires its class events (ClassEventDecl) with this id.
uint32_t AvatarOfBacking(std::string_view backing, uint64_t handle);

// RexFabric's own events of avatars (docs/content_and_classes.md, Class graphs), fired on the thread the avatar is
// spawned, ticked or removed on, each with the avatar's id first: spawned once its components are attached, tick each
// frame after its components ticked (with the seconds since the last), removed before its components detach. Lua gets
// the avatar itself, as for a class event.
inline constexpr std::string_view kAvatarSpawned = "avatar_spawned";
inline constexpr std::string_view kAvatarTick = "avatar_tick";
inline constexpr std::string_view kAvatarRemoved = "avatar_removed";

// The class every class is below.
inline constexpr std::string_view kObjectClass = "Object";

// The class every component type is below (docs/content_and_classes.md, Component classes). Each component type the
// game declares is also a class below it, with the type's properties, and a mod's class below one of those is a
// component class: usable wherever its game type is, with its own defaults, its own properties and a class graph.
inline constexpr std::string_view kComponentClass = "Component";

// RexFabric's own events of components, fired for each component of an avatar on the thread its avatar ticks on, each
// with the component's own id first (ComponentContext::id), which Lua and class graphs get as the component: attached
// once every component of its avatar is attached, tick every frame after it ticked (with the seconds since the last),
// detached before it detaches. A component class's graph runs them, Self the component.
inline constexpr std::string_view kComponentAttached = "component_attached";
inline constexpr std::string_view kComponentTick = "component_tick";
inline constexpr std::string_view kComponentDetached = "component_detached";

// What a component's functions are given: the avatar, where the component is, its values, and room for its own state.
struct ComponentContext {
  uint32_t avatar = 0;      // the avatar's id, as Lua has it
  uint32_t id = 0;          // the component's own, as its events are fired with
  std::string type;         // its type: the game's, or a component class below it
  std::string avatar_class;
  Object object;            // the game's object its avatar is (its backing's, an adopted one's), or none
  std::string name;         // the component's name in its class
  Transform world;          // where it is in the world now: the avatar's place and the components above it
  std::map<std::string, PropertyValue> properties;  // each of its type's properties, as the class sets it
  double seconds = 0.0;     // since the last tick; 0 when attached and detached
  std::any state;           // the component's own, kept from call to call for as long as the avatar is there
};

// A kind of component the game offers (docs/content_and_classes.md, Components): its properties, whether it has a
// place of its own, and what it does when its avatar is spawned, every tick while it's there, and when it goes. Each
// function runs on the game's thread and may throw: a throw is logged, and a tick that throws isn't called again.
struct ComponentDecl {
  // Under a path of the game's own ("TiP/FxEmitter").
  std::string path;
  std::string help;
  // The class it belongs on: only classes below it (or it) may have it, and the editors offer it to no others. Empty for
  // any class. An avatar patch may put it on the game's own objects whatever this says: the component checks what it's
  // on as it attaches.
  std::string for_class;
  // Whether it has a transform, relative to the component above it or to the avatar.
  bool transform = true;
  std::vector<PropertyDecl> properties;
  std::function<void(ComponentContext& context)> attach;
  std::function<void(ComponentContext& context)> tick;
  std::function<void(ComponentContext& context)> detach;
  // Shows a value set on one avatar's component while it's there (a graph's Set node, Lua's component:set), its
  // context's properties the new ones and its state kept. Unset: the component is detached and attached again with
  // them, so any component can be changed, as one of its own does it more smoothly.
  std::function<void(ComponentContext& context)> apply;
  // Where the game puts it in the world now, for a component the game places itself rather than its avatar (a socket on
  // a bone, which moves as the model is animated): given the game's object its avatar is and the component's values,
  // its place, or none for where its avatar and the components above it put it (no object, no such bone). Its own
  // transform is then an offset from there, and the components on it follow it. Asked once a tick, before its avatar's
  // components tick, and as its avatar's components attach; on the thread avatars tick on. Unset for a component its
  // avatar places.
  std::function<std::optional<Transform>(const Object& object, const AvatarValues& values)> socket;
};

// Declares one of the game's components. Before rexfabric::Start; false (logged) for a bad path, a taken one, or a
// property of a type that isn't there.
bool DeclareComponent(ComponentDecl decl);

// A world of the game's (docs/content_and_classes.md, Map edits): a place it loads, which mods' map edits change each
// time it's entered: avatars spawned in it, and later what a game's own kinds of edit do (a model replaced, an actor
// taken away).
struct WorldDecl {
  // Under a path of the game's own ("TiP/TitleScreen").
  std::string path;
  std::string help;
};

// Declares one of the game's worlds. Before rexfabric::Start; false (logged) for a bad path or a taken one.
bool DeclareWorld(WorldDecl decl);

// The world the game is in now, by its path, or empty for none of its declared worlds (between worlds, loading). The
// map edits for it are applied on the next tick, as the game's thread ticks RexFabric, and undone when the game leaves
// it: a new path, or the same one given again after an empty one, is a new visit. A mod's world (docs/
// content_and_classes.md, Worlds) may be given where the game is in the world it's built on: its edits are applied and
// its base's too. Any thread.
void SetWorld(std::string_view path);

// The game's world a world comes down to: itself for one of the game's, and for a mod's the game's world at the end of
// its bases; empty for no world RexFabric knows or one not built on the game's. Any thread.
std::string GameWorldOf(std::string_view path);

// One object of a world as a map edit entry has it (docs/content_and_classes.md, Worlds): its name, its kind (Spawn, with
// the class it spawns, or one of the game's kinds), its place and its values (a JSON object, as text). A template's own
// objects come to a world made from it in this shape, and a world's own objects go back to the game in it.
struct WorldObject {
  std::string name;
  std::string kind;
  std::string spawn;
  Transform transform;
  std::string values;
};

// How the game takes the player into a world and back, for full editor mode and the World editor (docs/
// content_and_classes.md, Full editor mode). Each is called from the editor's thread, hands the work to the game's
// thread and logs why it couldn't; any may be empty for a game that can't. Before rexfabric::Start.
//   enter             into a world (a mod's world, by its path). `editing`: to edit it, from a fresh state, its game
//                     logic and time stopped, rather than to play it
//   leave             back to where the player was
//   simulate          a world being edited set running (true) or stopped again (false) where it is
//   template_objects  the template's own objects (a game world's path), for a world made from it to take as its own;
//                     empty for a template the game can't list
struct WorldTravelDecl {
  std::function<void(std::string_view world, bool editing)> enter;
  std::function<void()> leave;
  std::function<void(bool running)> simulate;
  std::function<std::vector<WorldObject>(std::string_view template_world)> template_objects;
};
void DeclareWorldTravel(WorldTravelDecl decl);

// The game's world a mod's world is made from as a level of its own (docs/content_and_classes.md, Worlds): the template
// of the first world made from one in its chain, which the game loads without the template's own objects; empty for a
// world only built on bases, one of the game's, or none. Any thread.
std::string TemplateOf(std::string_view path);

// Every loaded mod's world made from a template, by its path, in load order: the worlds a game gives levels of their own.
// Any thread.
std::vector<std::string> TemplateWorlds();

// A world made from a template's own objects, as its editor has them while it's open (saved or not) and as loaded
// otherwise, in order: what a game puts in the level it loads the world as, for the kinds it makes itself rather than
// through their apply. Empty for a world not made from a template or one not loaded. Any thread.
std::vector<WorldObject> WorldObjects(std::string_view world);

// The kinds of a world made from a template's objects it owns, saved or not as WorldObjects has them: those it took as
// its own (Copy Template Objects, Remove All in World Settings) and those it has objects of. The game shows only the
// world's own objects of these, none for one it has none of, and its template's of the rest. Each with how many
// objects of it the world has. Any thread.
struct OwnedKind {
  std::string kind;
  size_t objects = 0;
};
std::vector<OwnedKind> WorldOwnedKinds(std::string_view world);

// A count that changes whenever what WorldObjects and WorldOwnedKinds give may have changed (the content loaded, an
// editor's unsaved change), for a game to work out again only then. Any thread.
uint64_t MapEditsRevision();

// The model file of a loaded mod's mesh asset ("MyMod/Town"; docs/content_and_classes.md, Meshes): the binary glTF
// beside it, for the game to read. None, with `why`, for a path that isn't one. Any thread.
std::optional<std::filesystem::path> MeshModelOf(std::string_view path, std::string* why = nullptr);

// The mods' part of a world's save (docs/content_and_classes.md, Saved with the world): the avatars spawned to be saved
// (rex.content.spawn's `saved`), each as a record of its class, where it is and the values it has of its own. The game
// writes WorldSaveData into its save as it saves a world, and gives RestoreWorldSave what it read back once that world
// has loaded, so they're spawned again where they were. A record whose class isn't loaded (its mod gone or turned off)
// isn't spawned: it's kept as it was and goes into the world's next save, so a mod turned off for a while finds its
// avatars again. Both on the thread the avatars tick on.
std::string WorldSaveData();
// Spawns the records in `data`, as WorldSaveData gave it, and keeps the ones it can't; empty for a world saved without
// any (a new one, or one saved without mods), which forgets the records kept for the last. Gives how many it spawned.
size_t RestoreWorldSave(std::string_view data);

// A part of a world's save the game keeps for itself beside the mods' avatars and data (docs/content_and_classes.md,
// Saved with the world): what it adds to its worlds for mods that isn't an avatar, such as Trouble in Paradise's mod
// packets poured on the ground. `save` gives the part as JSON text, empty for nothing to keep; `restore` gets what the
// world loaded with, empty for none, once its saved avatars are back. Both on the thread the avatars tick on. A part
// a save holds that no declaration names is kept as it came and saved again.
struct WorldSavePartDecl {
  std::string name;
  std::function<std::string()> save;
  std::function<void(std::string_view json)> restore;
};

// Declares a part. Before rexfabric::Start; false (logged) for a bad name, a taken one or a missing function.
bool DeclareWorldSavePart(WorldSavePartDecl decl);

// Game asset types (docs/content_and_classes.md, Game asset types): kinds of asset a game adds beside RexFabric's own,
// each a set of typed fields its files hold at their top level, laid out in a generic editor. RexFabric knows nothing
// of what they mean: it reads, checks, edits, renames, translates and lists them, and the game reads them back.
//
// A field can show only while another field holds one of some values, so one asset type can hold several shapes (a
// packet's shop level and price only while it's sold in the shop). Two fields may even share a name under conditions
// that never hold together, each typing the value its own way (a packet's look, a struct of its base's). A field
// hidden by its condition isn't loaded, checked or saved.
struct AssetFieldDecl {
  std::string name;
  ValueType type;
  // The default, for a single value; none is the type's empty value (an enum's first value, a struct's defaults).
  PropertyValue value;
  // As the editor names it; the name when empty.
  std::string label;
  std::string help;
  // Shown only while the field `when_field`, declared before it, holds one of `when_values`: an enum value's name, a
  // bool's "true" or "false", a number as text. Empty `when_field`: always shown.
  std::string when_field;
  std::vector<std::string> when_values;
  // Edited by the type's own editor (AssetTypeDecl::editor) alone, so left out of the field table; loaded, checked and
  // saved as any field is. Ignored for a type without an editor.
  bool custom = false;
  // Draws the field's value in its row of the field table in place of the generic widget, for a value the game shows
  // better itself (a choice whose names depend on the asset's other fields). It gets the asset's path and its fields as
  // JSON text as the editor holds them now (as AssetTypeDecl::editor does), and gives true when it changed them, `json`
  // then holding the asset's fields as they are now. With ImGui, as wide as the row's value column; on the UI thread.
  // Unset for the generic widget.
  std::function<bool(const std::string& path, std::string& json)> widget;
};

// One asset of a game asset type, as the game reads it.
struct GameAsset {
  std::string path;  // "TiP/Sand", "MyMod/RedSand"
  std::string mod;   // the mod it's from, empty for the game's own
  // Every field shown for it, as a JSON object of the fields by name: its value, or the field's default, each fitted to
  // its type (a struct with every field, an empty asset null) and its texts translated into the language the game
  // shows. The JSON is text, so a game reads it with whatever it parses JSON with.
  std::string json;
  // Its single fields as values (an enum's by its name), the containers and structs none: for reading the simple
  // fields without parsing the JSON.
  AvatarValues values;
};

// One layer of a game asset's 2D preview, drawn over the layers before it inside the preview's square: a picture (a
// mod's Texture asset, or an image file of the game's), as large as fits its part of the square with its shape kept,
// or a filled shape filling its part; each tinted.
struct PreviewLayer {
  std::string texture;            // a Texture asset ("MyMod/Icon"), empty for none
  std::filesystem::path file;     // an image file, when there's no texture
  // A string's picture when there's no file, as a picker shows it (StringChoiceIcon): `icon_of` the string list or table
  // ("TiP/Food"), `icon_value` the string. Drawn once the game has made it.
  std::string icon_of;
  std::string icon_value;
  // Another asset's thumbnail as the content browser shows it (its path), when there's no file or string's picture: a
  // variant's look on its pinata, a palette's. Drawn once it's made, square, in the middle of `rect`.
  std::string thumbnail;
  // A filled outline when there's no picture: points as fractions of `rect`, from its top left, in order round it.
  std::vector<std::array<float, 2>> shape;
  std::array<float, 4> rect{0.0f, 0.0f, 1.0f, 1.0f};    // left, top, width and height, as fractions of the square
  std::array<float, 4> colour{1.0f, 1.0f, 1.0f, 1.0f};  // the shape's fill, or the picture's tint: red, green, blue, alpha
  bool stretch = false;  // a picture fills `rect` exactly, its shape not kept (as a game stretches it over a box)
  // The part of the square it's cut to, as `rect` gives one; none while its width is 0.
  std::array<float, 4> clip{0.0f, 0.0f, 0.0f, 0.0f};
};

// One of the class's components as the viewport shows it, for a game that shows what it does (an emitter playing):
// where the avatar puts it and its values. An asset viewport's scene (AssetViewportScene) is made of them too.
struct ViewportPart {
  std::string name;
  std::string type;     // its component type ("TiP/FxEmitter")
  Transform world;      // in the avatar's space
  AvatarValues values;  // each of its type's properties, as the class sets it
  bool own = false;     // the class's own, not inherited
  // The part it's under, when it's under another (PatchViewportParts), and its own transform from there: a game whose
  // stage places a part itself (a socket on a bone, which moves as the model is animated) places the parts under it
  // from where it put it. Empty for a part on the avatar.
  std::string parent;
  Transform local;
  bool operator==(const ViewportPart&) const = default;
};

// What a game asset type's viewport shows of one asset (AssetViewportDecl::build): the values its backing is shown
// with, and parts on the stage beside it, each shown as the game's viewport renderer shows a component of its type in a
// class's viewport (an emitter playing). A part's type needn't be a declared component, only one the renderer knows.
struct AssetViewportScene {
  AvatarValues values;
  std::vector<ViewportPart> parts;
  bool operator==(const AssetViewportScene&) const = default;
};

// A game asset type's live 3D preview (docs/content_and_classes.md, Asset viewports): the viewport a class has, drawn
// by the game's viewport renderer as it draws a class's, showing an asset as its editor has it now, saved or not. Its
// toolbar plays it: Play and Pause (ViewportView::playing), Restart (ViewportView::replays), Loop
// (ViewportView::looping) and how long it's played (ViewportImage::time). What playing means is the game's to say.
struct AssetViewportDecl {
  // The backing the renderer shows, as a class's viewport shows its class's; empty for none, the parts alone.
  std::string backing;
  // What the viewport shows of the asset, built from its path and its fields as the editor has them now, given as
  // GameAsset::json has it but untranslated. Called as the editor opens and again whenever its fields change, not every
  // frame; a scene unlike the one it gave last starts everything over, as Restart does. May throw to say what it can't
  // show, which the editor shows over the viewport. Unset: the backing alone, with no values. On the UI thread.
  std::function<AssetViewportScene(const std::string& path, const std::string& json)> build;
  // Whether Loop starts on.
  bool looping = true;
  // What its thumbnail shows, when that differs from what its viewport shows (a pattern in its own greys, where its
  // viewport shows it in a preview palette): built from the asset as saved. Unset for `build`'s scene.
  std::function<AssetViewportScene(const std::string& path, const std::string& json)> thumbnail_build;
  // How every asset's thumbnail is framed, in place of a framing kept in each asset: with one, the type has no
  // Thumbnail field and its viewport no Capture Thumbnail, and each asset's thumbnail is made from its viewport so once
  // it's saved. None: framed as each asset keeps it (Capture Thumbnail), or the default way.
  std::optional<ViewportFraming> thumbnail;
};

// An event a game asset's own graph starts with (AssetTypeDecl::events).
struct AssetEventDecl {
  std::string event;  // its full name ("tip.star_leaf_pressed")
  std::string title;  // its node's title on the asset's graph ("On Pressed"); the event's own when empty
  // For an event made from an asset's fields (AssetTypeDecl::asset_events): the values the event's arguments after the
  // asset's path must equal for this node to run, in order ({"Romance"} for tip.catalog_action_bought(catalog, action)
  // and the action named Romance). Empty: the node runs for every firing for the asset.
  std::vector<std::string> match;
};

struct AssetTypeDecl {
  // The class its assets are, under a path of the game's own ("TiP/Packet"): an asset property of it picks one.
  std::string path;
  // What its files say under "asset" ("packet"): unique, and none of RexFabric's own kinds.
  std::string kind;
  // How the content browser names it ("Packet"): its New entry, its tiles, its editor's title.
  std::string label;
  // The submenu of the content browser's New menus it's in ("UI"), beside RexFabric's own Basic and Advanced (a game's
  // type may join either); empty for Other, after the rest.
  std::string category;
  std::string help;
  std::vector<AssetFieldDecl> fields;
  // The fields a new asset is asked for before it's made (a packet's base), each one of `fields`.
  std::vector<std::string> create_with;
  // A text or string field a new asset's name goes into, as a start ("name"); empty for none.
  std::string name_field;
  // What's wrong with an asset, given as GameAsset::json has it but untranslated: each problem a line its editor shows,
  // and the reason it isn't loaded. Unset or empty for nothing wrong. Any thread.
  std::function<std::vector<std::string>(const std::string& json)> check;
  // What's doubtful about an asset that loads all the same (a palette missing a colour, another asset it names not
  // loaded), given as `check` is: each a line its editor shows below the problems, in the warning colour. Unlike
  // `check`, it may read other assets, as it only runs while an editor is drawn, once they've loaded. Unset or empty for
  // nothing. On the UI thread.
  std::function<std::vector<std::string>(const std::string& json)> warn;
  // The game's own assets of the type, read only, listed first and in this order, and offered in every picker of it.
  // Each gives its path (under the game's own) and its JSON; `mod` and `values` are filled in.
  std::vector<GameAsset> built_in;
  // Its tiles' colour in the content browser, red, green and blue from 0 to 1.
  std::array<float, 3> colour{0.6f, 0.7f, 0.8f};
  // A 2D preview its editor shows of an asset as its fields are now, given as GameAsset::json has it but untranslated:
  // the layers to draw, bottom first (a star leaf: the leaf in its colour, its icon over it). Unset for no preview. On
  // the UI thread, every frame the editor is drawn.
  std::function<std::vector<PreviewLayer>(const std::string& json)> preview;
  // The type's own editor, for what the field table can't show well (a palette's colours over the pattern they colour):
  // drawn with ImGui, mouse and all, in the asset's editor below the field table, every frame the editor is drawn, on
  // the UI thread. It gets the asset's path and its fields as JSON text as the editor holds them now (every field shown
  // for it there, as its file has them: not fitted, so read them as a check reads a file), and gives true when it
  // changed them, `json` then holding the asset's fields as they are now. The editor takes that as it takes an edit in
  // the table: undone, redone and saved with the rest. EditorImage shows a picture made in code. Unset for the table
  // alone.
  std::function<bool(const std::string& path, std::string& json)> editor;
  // A live 3D viewport its editor shows of an asset as its fields are now, with Play, Pause, Restart and Loop
  // (AssetViewportDecl): beside the fields, or as the Viewport tab of an asset with a graph, in place of the 2D preview.
  // None for no viewport.
  std::optional<AssetViewportDecl> viewport;
  // Game events the game fires for one asset of the type, by full name ("tip.star_leaf_pressed"), each declared with
  // Namespace::Event and its Args naming the asset's path first. With any, each asset has a node graph of its own,
  // edited in its editor and kept beside its file (Leaf.graph.json, compiled to Leaf.graph.lua and run with the mod),
  // which starts with a node of each event that can't be deleted and runs when the game fires it for that asset.
  std::vector<AssetEventDecl> events;
  // Events made from an asset's own fields, beside `events`: given the asset's fields as JSON (as `check` gets them),
  // the event nodes its graph has for them (a shop catalog's "OnBought_Romance" for each of its actions, each matching
  // its action's name). They follow the fields: a node appears for a new one and goes (with what's linked to it kept as
  // a ghost, Blueprint style) when its field goes. A type with these has a graph even without `events`. On the UI thread.
  std::function<std::vector<AssetEventDecl>(const std::string& json)> asset_events;
};

// Declares one of the game's asset types. Before rexfabric::Start, after the types its fields name; false (logged)
// for a bad path, a taken path or kind, a field of a type that isn't there, a condition on a field that isn't declared
// before it, or a viewport with neither a backing nor a build.
bool DeclareAssetType(AssetTypeDecl decl);

// Every asset of a type: the game's own in their order, then the loaded mods', by mod load order, then by path. Any
// thread.
std::vector<GameAsset> GameAssets(std::string_view type);
// One asset of any game asset type, the game's or a loaded mod's; none for a path that isn't one. Any thread.
std::optional<GameAsset> FindGameAsset(std::string_view path);
// Goes up whenever a type's assets are loaded again (a mod turned on or off, a file changed), for a game keeping what
// it made of them. Any thread.
uint64_t GameAssetsRevision(std::string_view type);

// A picture a game makes in code, for its asset type's own editor (AssetTypeDecl::editor) to draw with ImGui (a palette
// over its pattern): the UI's texture (an ImTextureID) of it, kept under `key`, a name of the game's own for it
// ("TiP/PinataPalette:MyMod/Red:preview", the asset's path in it so two editors don't share one). It's made again from
// `rgba` (RGBA8, rows top first, tightly packed) whenever `version` isn't the one it was last made with, so a game gives
// the same version until its pixels change; `rgba` is read only then. 0 when it can't be made (no UI pictures, a size
// the pixels don't fill) and outside an editor. One not asked for in a while is freed. On the UI thread, inside an
// editor.
uint64_t EditorImage(std::string_view key, uint64_t version, uint32_t width, uint32_t height, std::span<const uint8_t> rgba);

// Edits a value of `type` with RexFabric's own widget for it, as the field table edits a field (an asset picked from the
// ones its mod may name, an enum's dropdown, a number), for a type's own editor or a field's widget to edit values it
// keeps deeper in its fields (a modifier of one of a map's entries). `value` is the value as JSON text (empty for none)
// and holds the edited value when it gives true. `id` is its ImGui id; it's as wide as there's room for. False and drawn
// as nothing outside an editor. On the UI thread, inside an editor.
bool EditValue(const char* id, const ValueType& type, std::string& value);

// The avatar patch whose editor is drawing its components now: what it targets and the keys it names, for a string
// list whose strings depend on what the patch adopts (StringListDecl::list: the bones of the pinatas wearing a pattern).
// None outside one. On the UI thread.
struct EditedPatch {
  std::string target;
  std::vector<std::string> keys;
};
std::optional<EditedPatch> EditingAvatarPatch();

// Draws a string's picture (HasChoiceIcons, StringChoiceIcon) as one ImGui item `size` on a side: the picture as large
// as fits with its shape kept, a question mark for none, nothing for one still being read. For pickers in editors. On
// the UI thread, inside an editor.
void ChoiceIconImage(std::string_view of, std::string_view value, float size);

// A kind of map edit the game offers beside RexFabric's own Spawn: a model swapped, an actor removed. Its functions run
// on the thread RexFabric ticks on, the game's, and may throw to refuse, with the reason as their message.
struct WorldRay;

struct MapEditKindDecl {
  // Under a path of the game's own ("TiP/ReplaceModel").
  std::string path;
  std::string help;
  // Whether an edit of it has a place in the world (a transform).
  bool transform = false;
  std::vector<PropertyDecl> properties;
  // Makes the edit in `world` as its values say; a handle of the game's to undo it with, 0 for nothing to undo.
  std::function<uint64_t(std::string_view world, const Transform& at, const AvatarValues& values)> apply;
  // Undoes an edit apply made, the world still there (when the world went first, the game's own leaving undid it).
  std::function<void(uint64_t handle)> undo;
  // Moves what apply made to a new place, when only its place changed (an editor's gizmo): false, or none, and it's
  // undone and made again instead.
  std::function<bool(uint64_t handle, const Transform& at)> move;
  // How the world editor shows an edit of it over the picture: as a point with its name (an edit with no shape of its
  // own, a sound or a spawn point, or one worth seeing at a glance, a signpost), or not, for one picked by clicking its
  // shape (`hit`). The selected edit always shows, with its gizmo.
  bool point = true;
  // How far along a ray (0 at its start, 1 at its end) what apply made is first met, none for a miss: a click on the
  // picture selects the edit whose shape it meets first. On the game's thread. Empty for a kind with no shape.
  std::function<std::optional<double>(uint64_t handle, const WorldRay& ray)> hit;
};

// Declares one of the game's kinds of map edit. Before rexfabric::Start, after the types its properties name; false
// (logged) for a bad path, a taken one, a property of a type that isn't there, or no apply.
bool DeclareMapEditKind(MapEditKindDecl decl);

// A value a material graph's pin carries: 1 to 4 floats, named as the graph's editor shows it ("Base Colour"). In the
// code a graph makes, an input of the Material node is the MaterialResult field of its name in lower case with
// underscores for spaces (base_colour).
struct MaterialPinDecl {
  std::string name;
  uint8_t width = 3;
  std::array<float, 4> initial{};
  std::string help;
};

// How a graph material's surface is lit (docs/materials.md, Shading models): the game's to say and to draw. Its
// inputs are the Material node's inputs it reads; the node greys out the rest.
struct ShadingModelDecl {
  std::string name;
  std::string help;
  std::vector<std::string> inputs;
};

// A node of the game's for its material graphs: one of its scene's values, each output an HLSL expression of the
// context `c` the game's shader gives the code (c.vertex_colour).
struct MaterialNodeDecl {
  std::string id;
  std::string title;
  // "Scene": slashes nest the add menu.
  std::string category;
  std::string help;
  std::vector<MaterialPinDecl> outputs;
  // One for each output.
  std::vector<std::string> code;
};

// A texture a graph material samples: a mod's Texture asset by its path, or one of the game's textures by its name.
struct MaterialTextureUse {
  std::string texture;
  bool game = false;
  bool cube = false;  // sampled by a direction, as a cube map
  bool operator==(const MaterialTextureUse&) const = default;
};

// A named value of a graph material (a Parameter node's), that what's drawn with the material may change without
// compiling it again: 1 to 4 floats.
struct MaterialParameterUse {
  std::string name;
  uint8_t width = 1;
  std::array<float, 4> value{};
};

// A graph material compiled (docs/materials.md, The code): HLSL defining the struct MaterialResult, with a field
// for each of its type's graph inputs, and `MaterialResult EvaluateMaterial(MaterialContext c)` filling it from the
// graph. The code samples texture n of `textures` with MaterialSample2D(c, n, uv) or MaterialSampleCube(c, n, dir) and
// reads parameter n of `parameters` with MaterialParameter(c, n), all of which the game's shader defines, as it does
// MaterialContext. A graph with problems has its problems and no code.
struct MaterialProgram {
  std::string shading_model;
  std::string code;
  std::vector<MaterialTextureUse> textures;
  std::vector<MaterialParameterUse> parameters;
  // The Material node's inputs the graph links, by name; the others are their initial values.
  std::vector<std::string> linked;
  std::vector<std::string> problems;
  // Of `code`, for the game keeping the shader it compiled from it.
  uint64_t hash = 0;
};

// A kind of material the game offers (docs/content_and_classes.md, Materials): what a material of it sets on what the
// game draws, as properties, and how the material editor previews one. A mod's material asset is of one of these
// types and gives its properties values; whatever the game draws with it (a model) reads them with FindMaterial.
struct MaterialTypeDecl {
  // Under a path of the game's own ("TiP/ModelMaterial").
  std::string path;
  std::string help;
  std::vector<PropertyDecl> properties;
  // The preview: one of the game's components shown alone in the editor's viewport, with these values, and the
  // material's path in its property `preview_material`. `preview_choice` names a property of the component the editor
  // lets its user pick (the model it's shown on), empty for none.
  std::string preview_component;
  AvatarValues preview_values;
  std::string preview_material;
  std::string preview_choice;

  // A graph material type (docs/materials.md): its materials are node graphs ending in a Material node, whose inputs
  // are these, lit by one of these shading models. The type's properties are the Material node's details (a blend
  // mode, two sided). The game compiles the code a graph makes (MaterialProgram) into its own shader. Empty for a type
  // whose materials only give its properties values.
  std::vector<MaterialPinDecl> graph_inputs;
  std::vector<ShadingModelDecl> shading_models;
  // The game's own nodes for its graphs: values of its scene (the vertex colour, the sun).
  std::vector<MaterialNodeDecl> graph_nodes;
  // The data table whose rows name the game's textures, which a graph's texture nodes may sample as well as the mods'
  // Texture assets ("TiP/Textures"); empty for the mods' alone.
  std::string game_textures;
  // What the game finds wrong with a graph's code once it has it (its shader compiler's errors), which the editor shows
  // with its problems; empty while it's fine or still being worked on. Any thread, and often.
  std::function<std::vector<std::string>(const MaterialProgram& program)> check_program;
};

// Declares one of the game's material types. Before rexfabric::Start, after the types its properties name; false
// (logged) for a bad path, a taken one, or a property of a type that isn't there.
bool DeclareMaterialType(MaterialTypeDecl decl);

// A material as it is now: its type, each single property's value (the material's, or its type's default), each map
// property's entries by key, and a version that goes up with any change (a save, an editor's unsaved change), for a
// game keeping what it made of it. A graph material has its graph compiled.
struct MaterialView {
  std::string type;
  AvatarValues values;
  std::map<std::string, std::map<std::string, PropertyValue>> maps;
  uint64_t version = 0;
  std::shared_ptr<const MaterialProgram> program;
};

// A loaded mod's material ("MyMod/Materials/Gold"), as its editor has it while one is open; none for a path that isn't
// one. Any thread.
std::optional<MaterialView> FindMaterial(std::string_view path);

// The game's picture of the world it's in, for editing it in place (docs/content_and_classes.md, Editing in the
// world): the camera it's drawn with, so the map edit editor draws its markers and gizmos over the picture, and hit
// tests of rays into the world, so it can place things on what's under the pointer.
struct WorldCamera {
  std::array<float, 16> view{};        // row vectors, as ViewportImage's, only turning and moving
  std::array<float, 16> projection{};  // onto the whole of the game's picture
  std::array<double, 3> eye{};
};

// A ray into the world, from one point toward another, and what it hit first: none where it hit nothing on its way.
struct WorldRay {
  std::array<double, 3> from{};
  std::array<double, 3> to{};
  bool operator==(const WorldRay&) const = default;
};
struct WorldHit {
  WorldRay ray;
  std::optional<std::array<double, 3>> point;
};

// The editor flying the game's camera through the world it edits (the right mouse held over the picture, docs/
// content_and_classes.md, Editing in the world): how far to turn it, in degrees right and up, and how to move it, along
// its own right, up and forward, each -1 to 1 of the game's flying speed, over `seconds`; `fast` while Shift is held.
struct WorldFly {
  double look_right = 0.0;
  double look_up = 0.0;
  std::array<double, 3> move{0.0, 0.0, 0.0};
  bool fast = false;
  double seconds = 0.0;
};

// Where on the window the game draws its picture (full editor mode's Viewport): left, top, right and bottom as fractions
// of the window, and the region's shape in pixels, width over height, which the game draws its picture at so it fills
// the region whatever its shape.
struct WorldPicturePlace {
  std::array<double, 4> region{0.0, 0.0, 1.0, 1.0};
  double aspect = 1.0;
};

struct WorldViewDecl {
  // The camera of the picture shown now; false while no world is shown. Any thread.
  std::function<bool(WorldCamera& camera)> camera;
  // The rays the editor wants hit tested, replacing the ones before; the game tests them on its own time. Any thread.
  std::function<void(std::vector<WorldRay> rays)> aim;
  // What the rays last tested hit, each with its ray. Any thread.
  std::function<std::vector<WorldHit>()> hits;
  // Flying the camera: the editor takes it over with the first and keeps it where it was flown, until `land` gives it
  // back to the game. Either may be empty for a game whose camera can't be flown. Any thread.
  std::function<void(const WorldFly& fly)> fly;
  std::function<void()> land;
  // Where the game draws its picture (WorldPicturePlace); none for the whole window, at the game's own shape. Called
  // each frame while it's placed, so a resized region reshapes the picture at once. May be empty for a game that can't.
  // Any thread.
  std::function<void(std::optional<WorldPicturePlace> place)> place;
};

// Registers the game's view of the world. Before rexfabric::Start; without one, map edits are edited by their values.
void SetWorldView(WorldViewDecl decl);

// A mod's texture asset's picture (docs/content_and_classes.md, Textures): RGBA8, rows top first, tightly packed.
struct TextureImage {
  std::vector<uint8_t> rgba;
  uint32_t width = 0;
  uint32_t height = 0;
  // Changes when the picture's file does, for a game keeping what it made of it.
  uint64_t version = 0;
};

// The picture of a loaded mod's texture asset ("MyMod/Pictures/Logo"), read from its file; none, with `why`, for a
// path that isn't one or a picture that can't be read. Any thread.
std::optional<TextureImage> LoadTextureImage(std::string_view path, std::string* why = nullptr);
// The version LoadTextureImage would give the picture now, without reading it: for a game checking whether what it made
// of one is out of date. None, with `why`, where LoadTextureImage finds no picture to read. Any thread.
std::optional<uint64_t> TextureImageVersion(std::string_view path, std::string* why = nullptr);

// The Avatar editor's viewport (docs/content_and_classes.md, The viewport): one avatar of the class being edited,
// alone, drawn by the game and shown by the editor, which draws the components' gizmos over it. What's asked for: the
// class as the editor has it now, saved or not, its components, and how the editor's camera looks at it.
// How a viewport's stage is lit (the toolbar's lighting): as the game lights it, dimmer, or nearly dark, for seeing
// what glows (an emissive pattern, a Light). The game decides what each looks like.
enum class ViewportLighting : uint8_t { kGame, kDim, kDark };

// What a viewport's stage stands on (the floor picker): nothing, the grid the editor draws, or a solid floor, which a
// game may make part of its stage (lit, in front of what's below it). Either floor is a ground the game's particles may
// hit, at the avatar's feet.
enum class ViewportFloor : uint8_t { kNone, kGrid, kSolid };

struct ViewportView {
  std::string class_path;
  std::string game_class;  // its nearest game class ("TiP/Signpost")
  std::string backing;     // the backing it has, its own or inherited
  AvatarValues values;     // every property's value, as the editor has them
  double yaw = 0.0;        // degrees the camera has gone round the avatar's up axis
  double pitch = 0.0;      // degrees the camera is above it
  double zoom = 1.0;       // 1 for the game's framing of the avatar and its components, more to come nearer
  uint32_t width = 0;      // the viewport's size, in pixels
  uint32_t height = 0;
  std::vector<ViewportPart> parts;  // every component with its place: the inherited first, each tree in order
  bool playing = true;     // its time runs (an emitter plays); paused, everything holds still
  bool looping = true;     // what plays starts again once it's done; off, it plays once and stays done (Loop)
  uint32_t replays = 0;    // goes up each time the editor asks for everything to start again
  bool hold_framing = false;  // a component is being dragged: the framing stays as it is, so the camera keeps still
  // Where what the camera goes round has been moved to from the game's framing (a middle mouse drag), in the avatar's
  // space; the camera moves with it.
  std::array<double, 3> pan{0.0, 0.0, 0.0};
  ViewportLighting lighting = ViewportLighting::kGame;
  ViewportFloor floor = ViewportFloor::kGrid;
  // Whether the game's framing follows what it shows as it moves (a running pinata, an effect's particles). Off, it's
  // framed once what it shows is there and then stays, until `refocus` goes up (Reset View).
  bool auto_focus = true;
  uint32_t refocus = 0;
  // A game asset type's viewport (AssetViewportDecl): the asset's path, `class_path` then empty, the backing the type's
  // and the values and parts its scene's. Empty for a class's viewport.
  std::string asset;
};

// What the game drew last for a viewport.
struct ViewportImage {
  uint64_t texture = 0;  // the UI's texture of it (an ImTextureID); 0 while there's none
  std::array<float, 2> uv_max{1.0f, 1.0f};  // the part of the texture it fills, from the top left
  // How a point in the avatar's space lands on it, for the gizmos: clip = point * view * projection with row vectors
  // (the layout ImGuizmo takes), x and y from -1 to 1 across the image, y up. The view only turns and moves (any scale
  // goes in the projection), as the gizmos are sized by it. `camera` false when the game can't say.
  bool camera = false;
  bool orthographic = false;
  std::array<float, 16> view{};
  std::array<float, 16> projection{};
  std::string message;  // what to show in its place while there's no image, as why
  // How far the camera is from what it goes round, in the avatar's units, so a drag can move it by as much as the
  // pointer moved; 0 when the game doesn't say.
  float focus_distance = 0.0f;
  // How long what it shows has played since it last started (ViewportView::replays), in seconds, for the time readout
  // of a viewport with one (an asset's); none when the game doesn't say, and the editor counts it itself.
  std::optional<double> time;
};

// A still picture of a viewport, for the content browser's thumbnails (docs/content_and_classes.md, Thumbnails):
// RGBA8, rows top first, tightly packed, its alpha straight (not premultiplied), what the stage left clear see through.
// No pixels, with `message` saying why, when the game couldn't make one.
struct ViewportCapture {
  std::vector<uint8_t> rgba;
  uint32_t width = 0;
  uint32_t height = 0;
  std::string message;
};

// What draws the viewports, each known by a number of its own. `show` comes from the UI thread every frame a viewport
// is seen and gives what was drawn last, the game drawing on its own time; `close` when the viewport goes. Either may
// be called on any thread, and neither should wait for the game.
//
// `capture`, which a game may leave unset, makes one picture of `view` on a stage of its own, under a viewport number
// of its own: as `show` would draw it at the view's width and height, after its time has run `seconds` of the stage's
// clock from the start (an effect played that far, so its particles are out; 0 for as soon as it shows). It's called on
// the UI thread and returns at once; the game draws on its own time and calls `done` once, on any thread, a few frames
// later, with the picture or with why there's none. `close` with the capture's number means it's no longer wanted:
// the game may stop, and a `done` after it is ignored. RexFabric asks for one capture at a time.
struct ViewportRenderer {
  std::function<ViewportImage(uint64_t viewport, const ViewportView& view)> show;
  std::function<void(uint64_t viewport)> close;
  std::function<void(uint64_t viewport, const ViewportView& view, double seconds, std::function<void(ViewportCapture)> done)> capture;
};

// Registers the game's viewport renderer, at any time, a later one replacing it. Until one is, the viewport says so and
// shows the components over a plain background.
void SetViewportRenderer(ViewportRenderer renderer);

// The game library (docs/content_and_classes.md, The game library): the files the game ships, listed read only in the
// content browser under a folder of their own ("Game Assets"), in folders a game makes from their names, each opening
// in a read only editor of its kind. Not to be mixed up with game asset types, which are kinds of asset mods make.
//
// One item of the library.
struct LibraryItem {
  // Where it shows, below the library's folder, each folder a part ("Models/actor/animal/rabbitnew/default"). Unique
  // among the items; a folder may share an item's path, as both show.
  std::string path;
  // A declared kind (LibraryKindDecl::kind), or one of none, which shows as a plain card with the view of none.
  std::string kind;
  // The game's own name for it ("aid_model_pinata_actor_animal_rabbitnew_default"): what Copy Path copies, what its
  // kind's functions are given, and what mods name it by. Unique among the items.
  std::string id;
  // The tile's first line, the last part of the path when empty; and its second, the kind's label when empty.
  std::string label;
  std::string sub;
};

// A small picture of a library item for its tile (LibraryKindDecl::thumbnail): RGBA8, rows top first, tightly packed.
struct LibraryPicture {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;
};
// The most a thumbnail is wide or tall: a bigger one is shown shrunk, but kept as it's given.
inline constexpr uint32_t kLibraryThumbnailSide = 128;

// A kind of library item: how its tiles look and what its editor shows.
struct LibraryKindDecl {
  std::string kind;   // what items name it by ("model")
  std::string label;  // how the browser names it ("Model")
  std::string help;
  std::array<float, 3> colour{0.6f, 0.7f, 0.8f};  // its tiles' card, red, green and blue from 0 to 1
  // The editor's body, given the item's id: drawn with ImGui, read only, below the header RexFabric draws (the item's
  // label, id and kind, Copy Path), every frame it's open, on the UI thread. EditorImage shows a picture made in code.
  // Unset for the header alone.
  std::function<void(const std::string& id)> view;
  // A live 3D viewport of the item, drawn by the game's viewport renderer beside the view, as a game asset type's is
  // (AssetViewportDecl): its `build` is given the item's id and an empty JSON object, once, as the editor opens. None
  // for no viewport.
  std::optional<AssetViewportDecl> viewport;
  // A picture of the item for its tile, in place of the kind's card, given its id: no more than kLibraryThumbnailSide
  // on a side. Called on a thread of RexFabric's own, one item at a time, only for tiles scrolled into view, and kept
  // a while once made; none for an item with no picture, which keeps the card. Unset for the card alone.
  std::function<std::optional<LibraryPicture>(const std::string& id)> thumbnail;
};

struct GameLibraryDecl {
  // Its folder at the top of the browser's tree, below Game Tables.
  std::string folder = "Game Assets";
  std::string help;
  // Every item, as the library has them now: none while the game is still finding them. Any thread; called only when
  // `revision` changes.
  std::function<std::vector<LibraryItem>()> items;
  // Changes whenever `items` would give something new. Any thread, every frame the browser is open.
  std::function<uint64_t()> revision;
  // What it's doing, for the browser's footer ("Indexing 12,000 of 49,257"), empty once it's idle. Any thread. Unset
  // for nothing to say.
  std::function<std::string()> status;
};

// Declares the game's library, once, and its kinds. Before rexfabric::Start; false (logged) for a second library, a
// missing function, or a kind that's taken or has no name.
bool DeclareGameLibrary(GameLibraryDecl decl);
bool DeclareLibraryKind(LibraryKindDecl decl);

// The components of every loaded avatar patch of `kind` naming one of `keys` (the patch keys, any case), as a viewport
// shows them (ViewportView::parts): each where its patch puts it on the avatar it adopts, with its values and the part
// it's under (ViewportPart::parent), each patch's trees in order, the patches in load order. Each is named by its patch
// and its own name ("MyMod/FirePatch/Fire"). For an asset viewport showing what a patch puts on the thing it previews (a
// pattern's components on its pinata). `values` are the exposed properties' values in place of the patches', as
// ObjectEntered takes them. Any thread.
std::vector<ViewportPart> PatchViewportParts(std::string_view kind, const std::vector<std::string>& keys, const std::map<std::string, std::string>& values = {});

// Opens the library item with this id in its editor, as a double click on its tile does, from a kind's view (an asset
// it names, one related to it). The content browser opens it on its next frame; nothing while it's closed. On the UI
// thread.
void OpenLibraryItem(std::string_view id);

// What an open library item's viewport is built from besides its id: the JSON its kind's viewport `build` is given
// ("{}" until a view sets another, and again once the editor closes). A view changes it to change what the viewport
// shows (an animation picked to play on a model): `build` is called again with it on the editor's next frame and the
// viewport starts over with the scene it gives. On the UI thread.
void SetLibraryViewportValue(std::string_view id, std::string json);
std::string LibraryViewportValue(std::string_view id);

// Whether a name works as an asset or folder name: letters, digits and _, starting with a letter, at most 64. With
// `why`, the reason it doesn't.
bool ValidName(std::string_view name, std::string* why = nullptr);

}  // namespace rexfabric::content
