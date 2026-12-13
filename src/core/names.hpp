// Human-readable Clickteam Fusion / MMF2 condition, action, expression, and object type names.
#pragma once
#include <string>

namespace pb {

enum class ItemKind { Condition, Action, Expression };

// Returns formatted names such as "Active.SetX", "Special.CompareGlobalValue", "Extension#3".
std::string item_name(ItemKind kind, int obj_type, int num);
const char* object_type_name(int obj_type);

}  // namespace pb
