#pragma once

#include "homeworldz/scene.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The named values a script keeps with its object (the llLinksetData
// functions): held on the root prim, shared by every script in the linkset,
// and kept with the object wherever it goes.
namespace homeworldz::region {

// What the functions answer, as Second Life numbers them.
constexpr std::int32_t linkset_data_ok = 0;
constexpr std::int32_t linkset_data_no_memory = 1;
constexpr std::int32_t linkset_data_no_key = 2;
constexpr std::int32_t linkset_data_protected = 3;
constexpr std::int32_t linkset_data_not_found = 4;
constexpr std::int32_t linkset_data_no_update = 5;

// All an object may keep: the bytes of every name and value, and 32 more for
// each value written with a password.
constexpr std::size_t linkset_data_capacity = 131072;

std::size_t linkset_data_used(const scene::LinksetData& data);

// Writes a value. An empty value deletes the name. A name written with a
// password is read, rewritten and deleted only with it.
std::int32_t linkset_data_write(scene::LinksetData& data, const std::string& name,
                                const std::string& value, const std::string& pass);
// The value, or nothing for a name not there or a password that is wrong.
std::string linkset_data_read(const scene::LinksetData& data, const std::string& name,
                              const std::string& pass);
std::int32_t linkset_data_delete(scene::LinksetData& data, const std::string& name,
                                 const std::string& pass);
// The names, in order, from `start` for `count` of them (all for a count
// under one); with a pattern, only those the regular expression is found in.
std::vector<std::string> linkset_data_keys(const scene::LinksetData& data, std::int32_t start,
                                           std::int32_t count, const std::string* pattern = nullptr);
// Deletes every name the pattern is found in that the password opens.
// Answers the names deleted, and how many matched but stayed.
std::vector<std::string> linkset_data_delete_found(scene::LinksetData& data,
                                                   const std::string& pattern,
                                                   const std::string& pass, std::int32_t& kept);

// The whole of it as bytes, to be stored with the prim, and back. Bytes that
// are not a store give an empty one.
std::vector<std::byte> pack_linkset_data(const scene::LinksetData& data);
scene::LinksetData unpack_linkset_data(const std::vector<std::byte>& bytes);

} // namespace homeworldz::region
