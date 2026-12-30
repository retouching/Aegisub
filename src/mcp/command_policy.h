// Copyright (c) 2026, Aegisub Sakiko Edition contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

/// @file command_policy.h
/// @see command_policy.cpp
/// @ingroup mcp

#pragma once

#include <string_view>

namespace mcp {

/// What a client can do with one of Aegisub's commands
struct CommandPolicy {
	enum Kind {
		Run,
		/// There is a tool to use instead, as the command opens a dialog or
		/// depends on where the cursor is
		Replaced,
		/// Only makes sense for the user
		User
	};
	Kind kind = Run;
	/// Tool to use, or why only the user can use it
	std::string_view note;
};

CommandPolicy GetCommandPolicy(std::string_view command);

/// Is an option one which could give a client more rights than the user gave
/// it, such as loading scripts?
bool IsOptionProtected(std::string_view option);

}
