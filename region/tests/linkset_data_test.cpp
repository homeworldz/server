#include "homeworldz/linkset_data.h"

#include <iostream>

namespace region = homeworldz::region;

namespace {
int failures = 0;
void check(bool condition, const char* what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
}
} // namespace

int main() {
    homeworldz::scene::LinksetData data;
    check(region::linkset_data_write(data, "", "v", "") == region::linkset_data_no_key, "a value needs a name");
    check(region::linkset_data_write(data, "colour", "red", "") == region::linkset_data_ok &&
          region::linkset_data_read(data, "colour", "") == "red", "what is written is read");
    check(region::linkset_data_write(data, "colour", "red", "") == region::linkset_data_no_update,
          "the same value again changes nothing");
    check(region::linkset_data_write(data, "colour", "blue", "") == region::linkset_data_ok &&
          region::linkset_data_read(data, "colour", "") == "blue", "a value is replaced");
    check(region::linkset_data_used(data) == 10, "the cost is the name and the value");

    // A password keeps a value from those without it.
    check(region::linkset_data_write(data, "secret", "42", "pw") == region::linkset_data_ok &&
          region::linkset_data_used(data) == 10 + 8 + 32, "a protected value costs 32 bytes more");
    check(region::linkset_data_read(data, "secret", "").empty() &&
          region::linkset_data_read(data, "secret", "no").empty() &&
          region::linkset_data_read(data, "secret", "pw") == "42", "only the password reads it");
    check(region::linkset_data_write(data, "secret", "43", "") == region::linkset_data_protected &&
          region::linkset_data_delete(data, "secret", "") == region::linkset_data_protected &&
          region::linkset_data_read(data, "secret", "pw") == "42", "and only the password changes it");
    check(region::linkset_data_read(data, "colour", "pw").empty(),
          "a password does not open what was written without one");

    // Names, in order, whole and in part, and by pattern.
    region::linkset_data_write(data, "count.a", "1", "");
    region::linkset_data_write(data, "count.b", "2", "");
    const auto all = region::linkset_data_keys(data, 0, 0);
    check((all == std::vector<std::string>{"colour", "count.a", "count.b", "secret"}), "every name, in order");
    check((region::linkset_data_keys(data, 1, 2) == std::vector<std::string>{"count.a", "count.b"}) &&
          region::linkset_data_keys(data, 9, 2).empty(), "a part of the names");
    const std::string counts = "^count\\.";
    check(region::linkset_data_keys(data, 0, 0, &counts).size() == 2, "the names a pattern is found in");
    const std::string broken = "(";
    check(region::linkset_data_keys(data, 0, 0, &broken).empty(), "a broken pattern finds nothing");

    std::int32_t kept = 0;
    const auto gone = region::linkset_data_delete_found(data, "^(count|secret)", "", kept);
    check(gone.size() == 2 && kept == 1 && data.size() == 2, "deleting by pattern leaves what is protected");
    check(region::linkset_data_delete(data, "nothing", "") == region::linkset_data_not_found &&
          region::linkset_data_write(data, "colour", "", "") == region::linkset_data_ok && data.size() == 1,
          "an empty value deletes the name");

    // Stored and restored whole.
    const auto packed = region::pack_linkset_data(data);
    const auto restored = region::unpack_linkset_data(packed);
    check(restored.size() == 1 && region::linkset_data_read(restored, "secret", "pw") == "42",
          "the store survives being packed");
    auto cut = packed;
    cut.pop_back();
    check(region::unpack_linkset_data(cut).empty(), "bytes that are not a store give an empty one");

    // The limit.
    homeworldz::scene::LinksetData full;
    check(region::linkset_data_write(full, "k", std::string(region::linkset_data_capacity - 1, 'x'), "") ==
              region::linkset_data_ok &&
          region::linkset_data_write(full, "j", "y", "") == region::linkset_data_no_memory,
          "a full store takes no more");

    if (failures == 0) std::cout << "linkset data tests passed\n";
    return failures == 0 ? 0 : 1;
}
