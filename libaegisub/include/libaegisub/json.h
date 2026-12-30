// Copyright (c) 2010, Amar Takhar <verm@aegisub.org>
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

#pragma once

#include <libaegisub/cajun/elements.h>
#include <libaegisub/cajun/writer.h>
#include <libaegisub/fs.h>

#include <sstream>
#include <utility>

namespace agi::json_util {

/// Parse a JSON stream.
/// @param stream JSON stream to parse
/// @return json::UnknownElement
json::UnknownElement parse(std::istream &stream);

/// Parse a json stream, with default handler.
/// @param file Path to JSON file.
/// @param default_config Default config file to load in case of nonexistent file
/// @return json::UnknownElement
json::UnknownElement file(agi::fs::path const& file, std::string_view default_config);

/// Parse a string. Unlike parse(), this doesn't log errors.
/// @throws json::Exception
json::UnknownElement from_string(std::string_view str);

/// Serialize a value on a single line, see JsonWriter::WriteLine
template<typename T>
std::string to_line(T const& value) {
	std::ostringstream stream;
	JsonWriter::WriteLine(value, stream);
	return stream.str();
}

enum class Type {
	Array,
	Object,
	Integer,
	Double,
	String,
	Boolean,
	Null
};

Type type_of(json::UnknownElement const& element);

/// Get a member of an object
/// @return nullptr if there is no such member
json::UnknownElement const* find(json::Object const& object, std::string_view name);

/// Get a string member of an object
/// @return nullptr if there is no such member or it isn't a string
json::String const* find_string(json::Object const& object, std::string_view name);

/// Get a member of an object which must be there and have the right type.
/// The index and cast operators of non-const objects instead add missing
/// members, and replace null ones.
/// @throws json::Exception
template<typename T>
T& get(json::Object& object, std::string_view name) {
	auto it = object.find(name);
	if (it == object.end())
		throw json::Exception("Missing member: " + std::string(name));
	static_cast<void>(static_cast<T const&>(std::as_const(it->second)));
	return static_cast<T&>(it->second);
}

}
