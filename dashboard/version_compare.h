/*
 * WiVRn VR streaming
 * Copyright (C) 2026  David Kalbermatten
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <string_view>

namespace wivrn
{
// Compares two version strings like "26.11-fast.8" segment by segment. A
// segment pair is compared numerically when both segments are digits (so
// "fast.10" is newer than "fast.9"), and lexicographically otherwise. A
// leading 'v' is ignored. Returns negative when a < b, zero when equal or
// when either input is empty (callers fail closed: no update prompt without
// a comparable version), positive when a > b. A version with fewer segments
// is older ("26.11" < "26.11.1").
int compare_versions(std::string_view a, std::string_view b);
} // namespace wivrn
