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

#include "version_compare.h"

#include <algorithm>
#include <cctype>

namespace wivrn
{
namespace
{
std::string_view strip_leading_v(std::string_view version)
{
	while (not version.empty() and (version[0] == 'v' or version[0] == 'V'))
		version.remove_prefix(1);
	return version;
}

std::string_view leading_digits(std::string_view segment)
{
	const auto it = std::find_if_not(segment.begin(), segment.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
	return segment.substr(0, static_cast<size_t>(it - segment.begin()));
}

// Digits without leading zeros, so "08" and "8" compare equal and lengths
// give the numeric ordering without parsing (no overflow concerns).
std::string_view trim_leading_zeros(std::string_view segment)
{
	const auto start = segment.find_first_not_of('0');
	if (start == std::string_view::npos)
		return {};
	return segment.substr(start);
}
} // namespace

int compare_versions(std::string_view a, std::string_view b)
{
	if (a.empty() or b.empty())
		return 0;

	a = strip_leading_v(a);
	b = strip_leading_v(b);

	while (true)
	{
		const auto dot_a = a.find('.');
		const auto dot_b = b.find('.');
		const auto segment_a = a.substr(0, dot_a);
		const auto segment_b = b.substr(0, dot_b);

		const auto digits_a = leading_digits(segment_a);
		const auto digits_b = leading_digits(segment_b);
		if (not digits_a.empty() and not digits_b.empty())
		{
			const auto trimmed_a = trim_leading_zeros(digits_a);
			const auto trimmed_b = trim_leading_zeros(digits_b);
			if (trimmed_a.size() != trimmed_b.size())
				return trimmed_a.size() < trimmed_b.size() ? -1 : 1;
			if (trimmed_a != trimmed_b)
				return trimmed_a < trimmed_b ? -1 : 1;

			const auto rest_a = segment_a.substr(digits_a.size());
			const auto rest_b = segment_b.substr(digits_b.size());
			if (rest_a != rest_b)
				return rest_a < rest_b ? -1 : 1;
			// numerically and suffix equal, continue with the remaining segments
		}
		else if (segment_a != segment_b)
		{
			return segment_a < segment_b ? -1 : 1;
		}

		if (dot_a == std::string_view::npos and dot_b == std::string_view::npos)
			return 0;
		if (dot_a == std::string_view::npos)
			return -1;
		if (dot_b == std::string_view::npos)
			return 1;
		a = a.substr(dot_a + 1);
		b = b.substr(dot_b + 1);
	}
}
} // namespace wivrn
