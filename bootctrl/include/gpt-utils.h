/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * LineageOS' gpt-utils.h with one more partition on the list of those that the
 * boot control HAL switches to the new slot: tzxflattest, Sony's TrustZone app
 * that keeps the unlock state. Stock's HAL switches it too.
 *
 * Before adding another name:
 * - It needs an _a and a _b partition, one of them marked active. The HAL stops
 *   at a pair without an active mark, possibly with some disks switched already.
 * - It must not be on the boot LUNs (sdb and sdc). Those switch as a whole.
 * - It must not be on the list twice. The second pass would undo the first.
 */

#pragma once

#include_next <gpt-utils.h>

namespace pdx267 {

constexpr bool IsSame(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

template <typename... Names>
constexpr int CountOf(const char* wanted, Names... names) {
    return (0 + ... + (IsSame(wanted, names) ? 1 : 0));
}

template <typename... Names>
constexpr int CountAll(Names...) {
    return sizeof...(Names);
}

enum { kLineagePartitions = CountAll(AB_PTN_LIST) };

static_assert(CountOf("tzxflattest", AB_PTN_LIST) == 0,
              "LineageOS' boot control HAL switches tzxflattest now: use it instead of this one");

}  // namespace pdx267

#undef AB_PTN_LIST
#define AB_PTN_LIST \
    PTN_SWAP_LIST, "boot", "system", "vendor", "odm", "modem", "bluetooth", "tzxflattest"

static_assert(pdx267::CountAll(AB_PTN_LIST) == pdx267::kLineagePartitions + 1,
              "LineageOS changed AB_PTN_LIST: bring the list above up to date");
