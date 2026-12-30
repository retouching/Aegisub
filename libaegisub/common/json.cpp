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

#include "libaegisub/json.h"

#include "libaegisub/cajun/reader.h"
#include "libaegisub/cajun/visitor.h"
#include "libaegisub/fs.h"
#include "libaegisub/io.h"
#include "libaegisub/log.h"

#include <boost/interprocess/streams/bufferstream.hpp>

namespace agi::json_util {

json::UnknownElement parse(std::istream &stream) {
	try {
		json::UnknownElement root;
		json::Reader::Read(root, stream);
		return root;
	} catch (json::Reader::ParseException& e) {
		LOG_E("json/parse") << "json::ParseException: " << e.what() << ", Line/offset: " << e.m_locTokenBegin.m_nLine + 1 << '/' << e.m_locTokenBegin.m_nLineOffset + 1;
		throw;
	} catch (json::Exception& e) {
		LOG_E("json/parse") << "json::Exception: " << e.what();
		throw;
	}
}

json::UnknownElement file(agi::fs::path const& file, std::string_view default_config) {
	try {
		if (fs::FileExists(file))
			return parse(*io::Open(file));
	}
	catch (fs::FileNotFound const&) {
		// Not an error
	}
	catch (json::Exception&) {
		// Already logged in parse
	}
	catch (agi::Exception& e) {
		LOG_E("json/file") << "Unexpected error when reading config file " << file << ": " << e.GetMessage();
	}
	boost::interprocess::ibufferstream stream(default_config.data(), default_config.size());
	return parse(stream);
}

json::UnknownElement from_string(std::string_view str) {
	boost::interprocess::ibufferstream stream(str.data(), str.size());
	json::UnknownElement root;
	json::Reader::Read(root, stream);
	return root;
}

Type type_of(json::UnknownElement const& element) {
	struct TypeVisitor final : json::ConstVisitor {
		Type type = Type::Null;
		void Visit(json::Array const&) override { type = Type::Array; }
		void Visit(json::Object const&) override { type = Type::Object; }
		void Visit(int64_t) override { type = Type::Integer; }
		void Visit(double) override { type = Type::Double; }
		void Visit(json::String const&) override { type = Type::String; }
		void Visit(bool) override { type = Type::Boolean; }
		void Visit(json::Null const&) override { type = Type::Null; }
	} visitor;
	element.Accept(visitor);
	return visitor.type;
}

json::UnknownElement const* find(json::Object const& object, std::string_view name) {
	auto it = object.find(name);
	return it == object.end() ? nullptr : &it->second;
}

json::String const* find_string(json::Object const& object, std::string_view name) {
	auto element = find(object, name);
	return element && type_of(*element) == Type::String ? &static_cast<json::String const&>(*element) : nullptr;
}

}
