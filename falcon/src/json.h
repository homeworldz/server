#pragma once

// LSL's JSON functions: llList2Json, llJson2List, llJsonGetValue,
// llJsonSetValue and llJsonValueType. A value's kind is told to a script by
// Second Life's marker strings (JSON_INVALID is U+FDD0, and the rest follow
// to JSON_DELETE at U+FDD8); JSON_APPEND is -1.

#include <string>
#include <vector>

#include "homeworldz/script/bytecode.h"

namespace homeworldz::script::json {

std::string from_list(const std::string& type, const std::vector<Value>& values);
std::vector<Value> to_list(const std::string& text);
std::string get_value(const std::string& text, const std::vector<Value>& path);
std::string value_type(const std::string& text, const std::vector<Value>& path);
std::string set_value(const std::string& text, const std::vector<Value>& path, const std::string& value);

} // namespace homeworldz::script::json
