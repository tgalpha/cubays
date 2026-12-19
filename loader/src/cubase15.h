#pragma once

#include "symbols_logic.h"
#include <span>
#include <string_view>

namespace cucu::cubase15 {

inline constexpr char version[] = "15.0.20.226";
bool matchesFile(const std::wstring& path);
sym::logic::Map profile();

// This build emits adjacent vftables without MSVC complete object locators.
// A table is identified by both the class and the offset of its subobject.
struct Table {
    const char* name;
    uint32_t subobject;
    uint32_t rva;
    uint32_t slots; // verified prefix, excluding any adjacent table
};
std::span<const Table> allTables();
const Table* table(std::string_view name, uint32_t subobject);
const Table* tableAt(uintptr_t rva);

} // namespace cucu::cubase15
