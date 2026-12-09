// The game's own nodes, made from what it declared with rexfabric::Namespace (game_api.md): a node to call each
// function, one for each constant and enum, Make, Get and Set nodes for each type and its fields, a node for each
// method, and an event node for each event. Their ids name what they stand for, so a graph keeps working as long as
// the game still declares it.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rexfabric/game_api.h>

#include "../content/classes.h"
#include "../content/game_assets.h"
#include "lua_compiler.h"
#include "node_library.h"

namespace rexfabric::graph {
namespace {

// Game events carry whatever the game fires them with; their declarations don't say what, so each gets this many
// Any outputs.
constexpr int kEventArgs = 3;

// "tip.Pinata" without its namespace: "Pinata".
std::string ShortName(const std::string& name, const std::string& space) { return name.size() > space.size() + 1 && name.starts_with(space + ".") ? name.substr(space.size() + 1) : name; }

// Without the underscore a part of a name starts with: "materials._define" is "materials.define".
std::string WithoutUnderscores(std::string_view local) {
  std::string shown;
  for (size_t i = 0; i < local.size(); ++i) {
    if (local[i] == '_' && (i == 0 || local[i - 1] == '.') && i + 1 < local.size() && local[i + 1] != '.') continue;
    shown += local[i];
  }
  return shown;
}

// Where a declaration goes in the add menu, and its node's title there and in full (without the namespace).
struct Placed {
  std::string category;
  std::string title;
  std::string full;
};

// The namespace's longest Category prefix the name starts with gives the category, and the title leaves it out,
// as the category already says it ("materials._define" under Materials is "define"). None: `fallback`, the full name.
Placed Place(const NamespaceDef& space, const std::string& name, std::string fallback) {
  const std::string local = ShortName(name, space.name);
  const std::pair<std::string, std::string>* best = nullptr;
  for (const auto& category : space.categories) {
    if (local.starts_with(category.first) && (!best || category.first.size() > best->first.size())) best = &category;
  }
  Placed placed{best ? best->second : std::move(fallback), WithoutUnderscores(local), {}};
  placed.full = placed.title;
  if (best && local.size() > best->first.size()) placed.title = WithoutUnderscores(std::string_view(local).substr(best->first.size()));
  return placed;
}

std::string CategoryOf(const NamespaceDef& space, const std::string& name, std::string fallback) { return Place(space, name, std::move(fallback)).category; }

PinType ValuePinType(ValueType type) {
  switch (type) {
    case ValueType::kBool: return {PinKind::kBool};
    case ValueType::kInt: return {PinKind::kInt};
    case ValueType::kFloat: return {PinKind::kFloat};
    case ValueType::kString: return {PinKind::kString};
    case ValueType::kObject: return {PinKind::kObject};
    case ValueType::kNone: break;
  }
  return {PinKind::kAny};
}

PinType FieldPinType(const FieldType& type) {
  switch (type.kind) {
    case FieldKind::kBool8:
    case FieldKind::kBool32: return {PinKind::kBool};
    case FieldKind::kF32:
    case FieldKind::kF64: return {PinKind::kFloat};
    case FieldKind::kPointer:
    case FieldKind::kStruct: return {PinKind::kObject, type.target ? type.target->name() : std::string()};
    case FieldKind::kCString:
    case FieldKind::kChars: return {PinKind::kString};
    default: return {PinKind::kInt};
  }
}

// A declaration's arguments as the game named them (Namespace::Args), each with the full name of the game type it
// carries ("part:Part": an address as a Part), or none; "->Vehicle" types the result the same way. An argument of
// one of the game's enums ("effect:fx.Effect") or Choices lists ("flag:crates.Flag") is picked from it instead. A plain
// value may be typed too ("seconds:float", "count:int", "name:string", "on:bool"), for an event whose values would
// otherwise be Any.
struct NamedArgs {
  std::vector<std::pair<std::string, std::string>> args;
  std::vector<ChoiceSource> choices;  // per argument
  std::vector<bool> optional;  // per argument: a typed one ending in '?' may be left unlinked
  std::vector<std::string> enums;  // per argument: the game enum it's a value of ("tip.Weather"), or empty
  std::vector<PinKind> plain;  // per argument: the plain value type it's named with, kAny for none
  std::string result;
};

// A plain value type an argument may be named with ("float"), kAny for none.
PinKind PlainKind(std::string_view type) {
  if (type == "float") return PinKind::kFloat;
  if (type == "int") return PinKind::kInt;
  if (type == "string") return PinKind::kString;
  if (type == "bool") return PinKind::kBool;
  return PinKind::kAny;
}

// Argument `index` is an object that may be left unlinked.
bool ArgOptional(const NamedArgs* named, size_t index) { return named && index < named->optional.size() && named->optional[index]; }

// An enum value as it's typed into a pin: hex, as the game's ids are.
std::string ChoiceText(int64_t value) {
  if (value < 0) return std::to_string(value);
  char text[24];
  std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

// What a namespace named a declaration's arguments, or null. Made once, for the library's nodes to keep.
const NamedArgs* NamedArgsOf(const NamespaceDef& space, const std::string& name) {
  static std::deque<NamedArgs> parsed;
  const auto found = std::find_if(space.args.begin(), space.args.end(), [&name](const auto& entry) { return entry.first == name; });
  if (found == space.args.end()) return nullptr;
  // A type the namespace declared, or none: an unknown one leaves the pin as it was.
  const auto typed = [&space](std::string_view type) {
    const std::string full = space.name + "." + std::string(type);
    return FindType(full) ? full : std::string();
  };
  NamedArgs& named = parsed.emplace_back();
  for (const std::string& entry : found->second) {
    if (entry.starts_with("->")) {
      named.result = typed(std::string_view(entry).substr(2));
      continue;
    }
    const size_t colon = entry.find(':');
    std::string type = colon == std::string::npos ? std::string() : entry.substr(colon + 1);
    // "vehicle:Vehicle?": the object may be left unlinked, which passes 0.
    const bool optional = type.ends_with('?');
    if (optional) type.pop_back();
    named.optional.push_back(optional);
    named.plain.push_back(PlainKind(type));
    if (named.plain.back() != PinKind::kAny) type.clear();
    named.args.emplace_back(entry.substr(0, colon), type.empty() ? std::string() : typed(type));
    ChoiceSource& choices = named.choices.emplace_back();
    const std::string full = space.name + "." + type;
    named.enums.push_back(!type.empty() && FindEnum(full) ? full : std::string());
    const auto named_as = [&full](const auto& list) { return list.first == full; };
    const auto listed = std::find_if(space.choices.begin(), space.choices.end(), named_as);
    const auto live = std::find_if(space.live_choices.begin(), space.live_choices.end(), named_as);
    if (type.empty()) {
      // A plain argument.
    } else if (listed != space.choices.end()) {
      choices.fixed = listed->second;
    } else if (live != space.live_choices.end()) {
      choices.live = live->second;
    } else if (const EnumDef* enumeration = FindEnum(full)) {
      for (const auto& [label, value] : enumeration->values) choices.fixed.emplace_back(label, ChoiceText(value));
    }
  }
  return &named;
}

// The pin of argument `index` (from 0): the name the game gave it, or Arg 1, Arg 2...
std::string ArgName(const NamedArgs* named, size_t index) {
  if (named && index < named->args.size() && !named->args[index].first.empty()) return TitleCase(named->args[index].first);
  return "Arg " + std::to_string(index + 1);
}

// The game type argument `index` carries, or empty.
std::string ArgType(const NamedArgs* named, size_t index) { return named && index < named->args.size() ? named->args[index].second : std::string(); }

// Argument `index`'s pin: an object of its game type when it has one; a value of its game enum where `plain` is any
// value (an event's, which fires the enum's number); otherwise `plain`, picked from its enum's values when it has one.
Pin ArgPin(const NamedArgs* named, size_t index, const PinType& plain) {
  const std::string type = ArgType(named, index);
  if (!type.empty()) {
    Pin pin = ObjectPin(ArgName(named, index), type);
    pin.required = !ArgOptional(named, index);
    return pin;
  }
  if (plain.kind == PinKind::kAny && named && index < named->enums.size() && !named->enums[index].empty()) return ValuePin(ArgName(named, index), {PinKind::kEnum, named->enums[index]});
  // A value the game would give as anything, typed by its name ("seconds:float").
  if (plain.kind == PinKind::kAny && named && index < named->plain.size() && named->plain[index] != PinKind::kAny) return ValuePin(ArgName(named, index), {named->plain[index]});
  Pin pin = ValuePin(ArgName(named, index), plain);
  if (named && index < named->choices.size() && !named->choices[index].empty() && (plain.kind == PinKind::kInt || plain.kind == PinKind::kString)) {
    pin.choices = &named->choices[index];
    if (!pin.choices->fixed.empty()) pin.initial = pin.choices->fixed.front().second;
  }
  return pin;
}

// A pin for each of a function's parameters from `first`. An object goes into an address parameter as its address
// (lua_game.cpp's CheckValue), so typed pins need nothing more.
std::vector<Pin> ArgPins(const FunctionDef& function, size_t first, const NamedArgs* named = nullptr) {
  std::vector<Pin> pins;
  for (size_t i = first; i < function.params.size(); ++i) pins.push_back(ArgPin(named, i - first, ValuePinType(function.params[i])));
  return pins;
}

// A function's arguments from `first`, as Lua, each separated from the last by a comma.
std::string ArgsText(Emitter& emit, const FunctionDef& function, size_t first, const NamedArgs* named = nullptr) {
  std::string args;
  for (size_t i = first; i < function.params.size(); ++i) {
    const std::string name = ArgName(named, i - first);
    // An optional object left unlinked is none: 0 for an address, nil otherwise.
    const bool none = ArgOptional(named, i - first) && !emit.Linked(name);
    args += (i > first ? ", " : "") + (none ? std::string(function.params[i] == ValueType::kInt ? "0" : "nil") : emit.Input(name));
  }
  return args;
}

// A method called on a Target that's missing (nil, a pin given nothing) or gone does nothing and gives nothing, as a
// blueprint's call on None does, rather than stopping the graph with an error every time it runs.
constexpr std::string_view kMethodHelper = "local function rf_method(target, name, ...)\n  if target == nil or target.valid == false then return nil end\n  return target[name](target, ...)\nend";

// `Target:name(args)` through rf_method.
std::string MethodCallText(Emitter& emit, const std::string& name, const FunctionDef& function) {
  emit.Helper("rf_method", kMethodHelper);
  const std::string args = ArgsText(emit, function, 1);
  return "rf_method(" + emit.Input("Target") + ", \"" + name + "\"" + (args.empty() ? std::string() : ", " + args) + ")";
}

// `callee(args)`, wrapped as its game type's object when the result is typed.
std::string CallText(Emitter& emit, const std::string& callee, const FunctionDef& function, size_t first, const NamedArgs* named = nullptr) {
  std::string call = callee + "(" + ArgsText(emit, function, first, named) + ")";
  if (named && !named->result.empty()) call = LuaPath(named->result) + "(" + call + ")";
  return call;
}

// The call as a statement, kept in Result when the function gives something back and Result is used.
void EmitCall(Emitter& emit, const std::string& callee, const FunctionDef& function, size_t first, const NamedArgs* named = nullptr) {
  const std::string call = CallText(emit, callee, function, first, named);
  emit.Line(function.result != ValueType::kNone && emit.Linked("Result") ? emit.Output("Result") + " = " + call : call);
}

// A pure function's or method's node (FunctionDef::pure): a value node, its call worked out where its Result is used,
// with no flow pins.
void SetUpPureCall(NodeDesc& desc, std::vector<Pin> inputs, Pin result, std::function<std::string(Emitter&)> call) {
  desc.role = NodeRole::kPure;
  desc.pins.inputs = std::move(inputs);
  desc.pins.outputs = {std::move(result)};
  desc.expression = [call = std::move(call)](Emitter& emit, std::string_view) { return call(emit); };
}

void AddFunction(Library& library, const std::string& category, const std::string& title, const FunctionDef& function, const NamedArgs* named) {
  const std::string description = function.description.empty() ? "Calls the game's " + function.name + "." : function.description;
  NodeDesc desc{.id = "game.call:" + function.name, .title = title, .category = category, .description = description};
  const bool typed = named && !named->result.empty();
  const auto result = [&] { return typed ? ObjectPin("Result", named->result) : ValuePin("Result", ValuePinType(function.result)); };
  if (function.pure && function.result != ValueType::kNone) {
    SetUpPureCall(desc, ArgPins(function, 0, named), result(), [&function, named](Emitter& emit) { return CallText(emit, LuaPath(function.name), function, 0, named); });
    library.Add(std::move(desc));
    return;
  }
  desc.pins.inputs = {ExecPin()};
  for (Pin& pin : ArgPins(function, 0, named)) desc.pins.inputs.push_back(std::move(pin));
  desc.pins.outputs = {ExecPin(kExecOut)};
  if (function.result != ValueType::kNone) desc.pins.outputs.push_back(result());
  desc.emit = [&function, named](Emitter& emit) { EmitCall(emit, LuaPath(function.name), function, 0, named); };
  library.Add(std::move(desc));
}

void AddConstant(Library& library, const std::string& category, const std::string& title, const ConstantDef& constant) {
  NodeDesc desc{.id = "game.const:" + constant.name, .title = title, .category = category, .description = "The game's constant " + constant.name + ".", .role = NodeRole::kPure};
  desc.pins.outputs = {ValuePin("Value", ValuePinType(TypeOf(constant.value)))};
  desc.expression = [path = LuaPath(constant.name)](Emitter&, std::string_view) { return path; };
  library.Add(std::move(desc));
}

void AddEnum(Library& library, const std::string& category, const std::string& title, const EnumDef& enumeration) {
  NodeDesc desc{.id = "game.enum:" + enumeration.name, .title = title, .category = category, .description = "A value of the game's " + enumeration.name + ".", .role = NodeRole::kPure};
  desc.pins.outputs = {DataPin("Value", PinKind::kInt)};
  SettingDesc value{.name = "Value", .kind = SettingKind::kChoice};
  for (const auto& [name, number] : enumeration.values) value.choices.push_back(name);
  if (!value.choices.empty()) value.initial = value.choices.front();
  desc.settings = {std::move(value)};
  desc.title_of = [name = TitleCase(title)](const Node& node) { return name + "." + SettingOf(node, "Value"); };
  desc.expression = [&enumeration](Emitter& emit, std::string_view) {
    const std::string value = emit.Setting("Value");
    const bool known = std::any_of(enumeration.values.begin(), enumeration.values.end(), [&](const auto& entry) { return entry.first == value; });
    if (!known) emit.Error(enumeration.name + " has no value " + value);
    return LuaPath(enumeration.name) + LuaMember(value);
  };
  library.Add(std::move(desc));
}

void AddType(Library& library, const std::string& category, const std::string& space, const TypeDef& type) {
  const std::string short_name = ShortName(type.name(), space);
  const std::string type_category = category + "/" + short_name;

  NodeDesc make{.id = "game.make:" + type.name(), .title = "Make " + short_name, .category = type_category, .description = "The " + short_name + " at Address, or nil for a null address.", .role = NodeRole::kPure};
  make.pins = {{DataPin("Address", PinKind::kInt, "")}, {ObjectPin(short_name, type.name())}};
  make.expression = [path = LuaPath(type.name())](Emitter& emit, std::string_view) { return path + "(" + emit.Input("Address") + ")"; };
  library.Add(std::move(make));

  // As Unreal's Cast To: any value in, the type's object out, and on through Valid or Not Valid. An object of another
  // type or an address is one of these when one is there; nil, anything else, or an object the game destroyed is not.
  const std::string as = "As " + short_name;
  NodeDesc cast{.id = "game.cast:" + type.name(), .title = "Cast To " + short_name, .category = type_category, .description = "Object as a " + short_name + ": goes on through Valid with it, or through Not Valid when it isn't one, is gone, or is nil.", .keywords = "cast convert is valid check"};
  cast.pins.inputs = {ExecPin(), DataPin("Object", PinKind::kAny)};
  cast.pins.outputs = {ExecPin("Valid"), ExecPin("Not Valid"), ObjectPin(as, type.name())};
  cast.emit = [path = LuaPath(type.name()), as](Emitter& emit) {
    const std::string value = emit.Output("Value");
    const std::string object = emit.Output(as);
    emit.Line(value + " = " + emit.Input("Object"));
    emit.Line(object + " = (type(" + value + ") == \"userdata\" or math.type(" + value + ") == \"integer\") and " + path + "(" + value + ") or nil");
    emit.Line("if " + object + " ~= nil and " + object + ".valid then");
    emit.Indent();
    emit.Chain("Valid");
    emit.Dedent();
    if (emit.Linked("Not Valid")) {
      emit.Line("else");
      emit.Indent();
      emit.Chain("Not Valid");
      emit.Dedent();
    }
    emit.Line("end");
  };
  library.Add(std::move(cast));

  for (const FieldDef& field : type.fields()) {
    const std::string label = short_name + "." + field.name;
    const PinType value_type = FieldPinType(field.type);
    // Arrays index from 1, as Lua tables do.
    std::vector<Pin> target = {ObjectPin("Target", type.name())};
    if (field.count) target.push_back(DataPin("Index", PinKind::kInt, "1"));
    const auto access = [name = field.name, array = field.count != 0](Emitter& emit) { return emit.Input("Target") + LuaMember(name) + (array ? "[" + emit.Input("Index") + "]" : std::string()); };

    NodeDesc get{.id = "game.get:" + type.name() + "." + field.name, .title = "Get " + label, .category = type_category, .description = "Reads " + label + (field.count ? ", element Index of " + std::to_string(field.count) : std::string()) + ".", .role = NodeRole::kPure};
    get.pins = {target, {ValuePin("Value", value_type)}};
    get.expression = [access](Emitter& emit, std::string_view) { return access(emit); };
    library.Add(std::move(get));

    if (field.type.kind == FieldKind::kStruct || field.type.kind == FieldKind::kCString) continue;
    NodeDesc set{.id = "game.set:" + type.name() + "." + field.name, .title = "Set " + label, .category = type_category, .description = "Writes " + label + "."};
    set.pins.inputs = {ExecPin()};
    for (const Pin& pin : target) set.pins.inputs.push_back(pin);
    set.pins.inputs.push_back(ValuePin("Value", value_type));
    set.pins.outputs = {ExecPin(kExecOut)};
    set.emit = [access](Emitter& emit) { emit.Line(access(emit) + " = " + emit.Input("Value")); };
    library.Add(std::move(set));
  }

  for (const auto& [name, function] : type.methods()) {
    // Titled as a blueprint's nodes are ("Start Romance Maze"), its type in its category and in what finds it.
    const std::string description = function.description.empty() ? "Calls " + short_name + "'s " + name + " on Target." : function.description;
    NodeDesc method{.id = "game.method:" + type.name() + ":" + name, .title = TitleCase(name), .category = type_category, .description = description, .keywords = short_name + " " + name};
    if (function.pure && function.result != ValueType::kNone) {
      std::vector<Pin> inputs = {ObjectPin("Target", type.name())};
      for (Pin& pin : ArgPins(function, 1)) inputs.push_back(std::move(pin));
      SetUpPureCall(method, std::move(inputs), ValuePin("Result", ValuePinType(function.result)), [&function, name = name](Emitter& emit) { return MethodCallText(emit, name, function); });
      library.Add(std::move(method));
      continue;
    }
    method.pins.inputs = {ExecPin(), ObjectPin("Target", type.name())};
    for (Pin& pin : ArgPins(function, 1)) method.pins.inputs.push_back(std::move(pin));
    method.pins.outputs = {ExecPin(kExecOut)};
    if (function.result != ValueType::kNone) method.pins.outputs.push_back(ValuePin("Result", ValuePinType(function.result)));
    method.emit = [&function, name = name](Emitter& emit) {
      const std::string call = MethodCallText(emit, name, function);
      emit.Line(function.result != ValueType::kNone && emit.Linked("Result") ? emit.Output("Result") + " = " + call : call);
    };
    library.Add(std::move(method));
  }
}

// Cast To for a game class without a type of its own (rexfabric/content.h): an object of its type that the class's
// test takes. Classes standing for a type have the type's Cast To. Mods' classes have none: nothing can be one yet.
void AddClassCast(Library& library, const content::Class& game_class) {
  const std::string short_name = game_class.path.substr(game_class.path.rfind('/') + 1);
  const std::string folder = game_class.path.substr(0, game_class.path.rfind('/'));
  const std::string as = "As " + short_name;
  NodeDesc cast{.id = "content.cast:" + game_class.path, .title = "Cast To " + short_name, .category = "Classes/" + folder, .description = "Object as a " + game_class.path + ": goes on through Valid with it, or through Not Valid when it isn't one, is gone, or is nil." + (game_class.help.empty() ? std::string() : "\n" + game_class.help), .keywords = "cast convert is valid check class"};
  cast.pins.inputs = {ExecPin(), DataPin("Object", PinKind::kAny)};
  cast.pins.outputs = {ExecPin("Valid"), ExecPin("Not Valid"), ObjectPin(as, game_class.path)};
  cast.emit = [path = game_class.path, as](Emitter& emit) {
    const std::string object = emit.Output(as);
    emit.Line(object + " = rex.content.cast(" + emit.Input("Object") + ", " + LuaQuote(path) + ")");
    emit.Line("if " + object + " ~= nil then");
    emit.Indent();
    emit.Chain("Valid");
    emit.Dedent();
    if (emit.Linked("Not Valid")) {
      emit.Line("else");
      emit.Indent();
      emit.Chain("Not Valid");
      emit.Dedent();
    }
    emit.Line("end");
  };
  library.Add(std::move(cast));
}

// Turns each address the game fires an event with, from argument `first` on, into its type's object (nil for none)
// before anything reads it.
void ConvertArgs(Emitter& emit, const NamedArgs* named, size_t first, size_t count) {
  for (size_t i = first; i < count; ++i) {
    const std::string type = ArgType(named, i);
    if (!type.empty()) emit.Line(emit.Param(ArgName(named, i)) + " = " + LuaPath(type) + "(" + emit.Param(ArgName(named, i)) + ")");
  }
}

// A field event (node_library.h, IsFieldEvent) runs only when the values after the asset are its match, in order. Each
// is compared as text, so a number the game fires matches the text of it.
void EmitMatchGuard(Emitter& emit, const NamedArgs* named, size_t count, const std::vector<std::string>& match) {
  if (match.empty()) return;
  if (match.size() >= count) {
    emit.Error("It matches " + std::to_string(match.size()) + " values after the asset, but the event has " + std::to_string(count - 1));
    return;
  }
  std::string differs;
  for (size_t i = 0; i < match.size(); ++i) differs += (i > 0 ? " or " : "") + std::string("tostring(") + emit.Param(ArgName(named, i + 1)) + ") ~= " + LuaQuote(match[i]);
  emit.Line("if " + differs + " then return end");
}

// An event's handler: rex.on with the values the game fires it with, each address made its type's object. For an
// asset's own graph, `own` returns at once when the first value, the asset fired for, isn't the graph's asset, or for a
// field event when the values after it aren't its match. An avatar event's first value comes as the avatar already
// (content::IsAvatarEvent), so it's left as it is.
void EmitEventHandler(Emitter& emit, const std::string& event, const NamedArgs* named, size_t count, bool own, bool avatar_first) {
  std::string params;
  for (size_t i = 0; i < count; ++i) params += (i > 0 ? ", " : "") + emit.Param(ArgName(named, i));
  emit.Line("rex.on(" + LuaQuote(event) + ", function(" + params + ")");
  emit.Open();
  if (own) {
    // The asset is the script's own as it's loaded, so a renamed or copied asset's graph needs no compiling again.
    if (emit.options().asset.empty()) emit.Error("This event only runs on a game asset's own graph");
    const std::string asset = emit.State("Asset", "rex.content.script_asset()");
    emit.Line("if " + emit.Param(ArgName(named, 0)) + " ~= " + asset + " then return end");
    // Before the values are made objects, so the match reads them as the game fired them.
    EmitMatchGuard(emit, named, count, MatchOf(emit.node()));
  }
  ConvertArgs(emit, named, own || avatar_first ? 1 : 0, count);
  emit.Chain(kExecOut);
  emit.Close();
  emit.Line("end)");
}

void AddEvent(Library& library, const std::string& category, const std::string& title, const std::string& event, const NamedArgs* named) {
  NodeDesc desc{.id = "game.event:" + event, .title = title, .category = category, .description = "Runs when the game fires " + event + ", with whatever it fires it with.", .role = NodeRole::kEvent, .delegate = true};
  // As many values as the game named, or kEventArgs.
  const size_t count = named ? named->args.size() : static_cast<size_t>(kEventArgs);
  // A game class's event of its avatars (ClassDecl::events) comes with the avatar first, as an avatar of that class.
  const std::optional<content::DeclaredClassEvent> for_avatars = content::FindClassEvent(event);
  desc.pins.outputs = {ExecPin(kExecOut)};
  for (size_t i = 0; i < count; ++i) desc.pins.outputs.push_back(i == 0 && for_avatars ? ObjectPin(ArgName(named, 0), for_avatars->for_class) : ArgPin(named, i, {PinKind::kAny}));
  desc.emit = [event, named, count, avatar_first = for_avatars.has_value()](Emitter& emit) { EmitEventHandler(emit, event, named, count, false, avatar_first); };
  library.Add(std::move(desc));

  // The same event on an avatar class's own graph (docs/content_and_classes.md, Class graphs): the avatar it's fired for
  // is Self, so the node leaves it out. Not in the add menu: a new class graph starts with one of each.
  if (for_avatars) {
    NodeDesc avatars{.id = ClassEventNode(event), .title = for_avatars->decl.title.empty() ? title : for_avatars->decl.title, .description = "Runs when the game fires " + event + " for an avatar of this class, as Self.", .role = NodeRole::kEvent, .delegate = true};
    avatars.pins.outputs = {ExecPin(kExecOut)};
    for (size_t i = 1; i < count; ++i) avatars.pins.outputs.push_back(ArgPin(named, i, {PinKind::kAny}));
    avatars.emit = [event, named, count](Emitter& emit) {
      std::vector<std::string> params;
      for (size_t i = 1; i < count; ++i) params.push_back(emit.Param(ArgName(named, i)));
      EmitClassEvent(emit, event, params, [&] { ConvertArgs(emit, named, 1, count); });
    };
    library.Add(std::move(avatars));
  }

  // The same event on a game asset's own graph (content.h, AssetTypeDecl::events): its first value is the asset the
  // game fires it for, which the node leaves out and checks, so the graph runs for its own asset alone. Not in the add
  // menu: a new asset graph starts with one of each. A field event (AssetTypeDecl::asset_events) is one of these with
  // its own title and the values after the asset it runs for.
  const std::string own_title = content::AssetEventTitle(event);
  NodeDesc own{.id = AssetEventNode(event), .title = own_title.empty() ? title : own_title, .description = "Runs when the game fires " + event + " for this asset.", .role = NodeRole::kEvent, .delegate = true};
  own.title_of = [title = own.title](const Node& node) {
    std::string titled = node.Setting(kTitleSetting);
    return titled.empty() ? title : titled;
  };
  own.pins.outputs = {ExecPin(kExecOut)};
  for (size_t i = 1; i < count; ++i) own.pins.outputs.push_back(ArgPin(named, i, {PinKind::kAny}));
  own.emit = [event, named, count](Emitter& emit) { EmitEventHandler(emit, event, named, count, true, false); };
  library.Add(std::move(own));
}

}  // namespace

void AddGameNodes(Library& library) {
  // Any game object's address, and whether there is one.
  NodeDesc address{.id = "game.address", .title = "Address Of", .category = "Game", .description = "Where an object is in guest memory.", .role = NodeRole::kPure};
  address.pins = {{ObjectPin("Object", {})}, {DataPin("Address", PinKind::kInt)}};
  address.expression = [](Emitter& emit, std::string_view) { return emit.Input("Object") + ".address"; };
  library.Add(std::move(address));

  // The declarations live as long as the process, so the nodes keep references to them.
  for (const std::unique_ptr<NamespaceDef>& space : Namespaces()) {
    // The namespace's own categories, top level in the add menu; Game/<namespace> for the rest.
    const std::string game = "Game/" + space->name;
    std::vector<Placed> functions, constants, enums, events;
    for (const FunctionDef& function : space->functions) functions.push_back(Place(*space, function.name, game + "/Functions"));
    for (const ConstantDef& constant : space->constants) constants.push_back(Place(*space, constant.name, game + "/Constants"));
    for (const EnumDef& enumeration : space->enums) enums.push_back(Place(*space, enumeration.name, game + "/Enums"));
    for (const std::string& event : space->events) {
      Placed placed = Place(*space, event, game + "/Events");
      placed.title = "On " + placed.title;
      placed.full = "On " + placed.full;
      events.push_back(std::move(placed));
    }
    // Titles two nodes of one category would share ("npcs._get", "player._get": Get) keep their full names there.
    std::map<std::pair<std::string, std::string>, int> titles;
    for (const std::vector<Placed>* list : {&functions, &constants, &enums, &events}) {
      for (const Placed& placed : *list) ++titles[{placed.category, TitleCase(placed.title)}];
    }
    const auto title = [&titles](const Placed& placed) { return titles[{placed.category, TitleCase(placed.title)}] > 1 ? placed.full : placed.title; };
    for (size_t i = 0; i < functions.size(); ++i) AddFunction(library, functions[i].category, title(functions[i]), space->functions[i], NamedArgsOf(*space, space->functions[i].name));
    for (size_t i = 0; i < constants.size(); ++i) AddConstant(library, constants[i].category, title(constants[i]), space->constants[i]);
    for (size_t i = 0; i < enums.size(); ++i) AddEnum(library, enums[i].category, title(enums[i]), space->enums[i]);
    for (const std::unique_ptr<TypeDef>& type : space->types) AddType(library, CategoryOf(*space, type->name(), game), space->name, *type);
    for (size_t i = 0; i < events.size(); ++i) AddEvent(library, events[i].category, title(events[i]), space->events[i], NamedArgsOf(*space, space->events[i]));
  }
  for (const std::string& path : content::ClassPaths()) {
    const std::optional<content::Class> game_class = content::FindClass(path);
    if (game_class && game_class->mod.empty() && game_class->type.empty() && !content::TypeOfClass(path).empty()) AddClassCast(library, *game_class);
  }
}

}  // namespace rexfabric::graph
