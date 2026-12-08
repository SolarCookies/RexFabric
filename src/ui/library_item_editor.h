// The editor of an item of the game library (docs/content_and_classes.md, The game library): read only, its header
// (its label, its id, its kind, where it shows, Copy Path) above what its kind shows of it (LibraryKindDecl::view).
// Its path is the item's id.

#pragma once

#include <memory>
#include <string>

#include "asset_editors.h"

namespace rexfabric::ui {

std::unique_ptr<AssetEditor> OpenLibraryItemEditor(EditorHost& host, const std::string& id);

}  // namespace rexfabric::ui
