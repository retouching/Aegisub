// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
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

#include "libaegisub/cajun/writer.h"

#include <cmath>
#include <iomanip>
#include <limits>
#include <unicode/utf8.h>

namespace agi {
void JsonWriter::NewElement(bool first) {
	if (!first) ostr << ',';
	if (!line) ostr << '\n' << indent;
}

void JsonWriter::Close(char bracket) {
	indent.pop_back();
	if (!line) ostr << '\n' << indent;
	ostr << bracket;
}

void JsonWriter::Visit(json::Array const& array) {
	if (array.empty()) {
		ostr << "[]";
		return;
	}

	indent += '\t';
	ostr << '[';

	bool first = true;
	for (auto const& entry : array) {
		NewElement(first);
		first = false;

		Visit(entry);
	}

	Close(']');
}

void JsonWriter::Visit(json::Object const& object) {
	if (object.empty()) {
		ostr << "{}";
		return;
	}

	indent += '\t';
	ostr << '{';

	bool first = true;
	for (auto const& entry : object) {
		NewElement(first);
		first = false;

		Visit(entry.first);
		ostr << (line ? ":" : " : ");
		Visit(entry.second);
	}

	Close('}');
}

void JsonWriter::Visit(double d) {
	if (line && !std::isfinite(d)) {
		ostr << "null";
		return;
	}

	ostr << std::setprecision(line ? std::numeric_limits<double>::max_digits10 : 20) << d;

	// Keep integral values recognizable as doubles, unless they are written
	// with an exponent, which can't be followed by a fractional part
	double unused;
	if (!std::modf(d, &unused) && !(line && std::abs(d) >= 1e17))
		ostr << ".0";
}

void JsonWriter::Visit(std::string const& str) {
	ostr << '"';

	for (size_t i = 0; i < str.size(); ) {
		size_t start = i;
		UChar32 c;
		U8_NEXT(str.data(), i, str.size(), c);

		switch (c) {
			case '"':  ostr << "\\\""; break;
			case '\\': ostr << "\\\\"; break;
			case '\b': ostr << "\\b";  break;
			case '\f': ostr << "\\f";  break;
			case '\n': ostr << "\\n";  break;
			case '\r': ostr << "\\r";  break;
			case '\t': ostr << "\\t";  break;
			default:
				if (line && c < 0)
					ostr << "\xEF\xBF\xBD"; // U+FFFD
				else if (line && c < 0x20)
					ostr << "\\u00" << (c < 0x10 ? '0' : '1') << "0123456789abcdef"[c % 16];
				else
					ostr.write(str.data() + start, i - start);
				break;
		}
	}

	ostr << '"';
}

void JsonWriter::Visit(int64_t i) { ostr << i; }
void JsonWriter::Visit(bool b) { ostr << (b ? "true" : "false"); }
void JsonWriter::Visit(json::Null const&) { ostr << "null"; }
void JsonWriter::Visit(json::UnknownElement const& unknown) { unknown.Accept(*this); }
}
