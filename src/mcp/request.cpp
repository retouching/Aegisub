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

/// @file request.cpp
/// @see request.h
/// @ingroup mcp

#include "request.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../async_video_provider.h"
#include "../format.h"
#include "../include/aegisub/context.h"
#include "../project.h"

#include <libaegisub/dispatch.h>
#include <libaegisub/format.h>
#include <libaegisub/image.h>
#include <libaegisub/json.h>

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <unordered_map>
#include <wx/image.h>
#include <wx/mstream.h>

namespace mcp {

Request::Request(agi::Context *c, agi::mcp::WindowServer::Call call, std::function<void ()> on_finish)
: call(std::move(call))
, on_finish(std::move(on_finish))
, c(c)
{
}

void Request::Finish(json::Object result) {
	if (!on_finish) return;

	if (!dialogs.empty()) {
		json::Array list;
		for (auto const& dialog : dialogs) {
			json::Object entry;
			entry["title"] = dialog.title;
			if (!dialog.message.empty()) entry["message"] = dialog.message;
			if (!dialog.answer.empty()) entry["answer"] = dialog.answer;
			if (!dialog.choices.empty()) {
				json::Array choices;
				for (auto const& choice : dialog.choices) choices.push_back(choice);
				entry["choices"] = std::move(choices);
			}
			list.push_back(std::move(entry));
		}
		json::Object block;
		block["type"] = "text";
		block["text"] = "Aegisub opened these dialogs, which were answered without asking the user: " + agi::json_util::to_line(list);
		static_cast<json::Array&>(result["content"]).push_back(std::move(block));
	}

	call.finish(std::move(result));
	// This may be what keeps the request alive
	auto callback = std::exchange(on_finish, nullptr);
	callback();
}

void Request::FinishAsync(std::shared_ptr<Request> request, json::Object result) {
	// std::function needs functions which can be copied, unlike JSON values
	agi::dispatch::Main().Async([request = std::move(request), result = std::make_shared<json::Object>(std::move(result))] {
		request->Finish(std::move(*result));
	});
}

void Request::Fail(std::string message) {
	Finish(agi::mcp::TextResult(std::move(message), true));
}

std::vector<AssDialogue *> Request::FindLines(std::vector<int> const& ids) const {
	std::unordered_map<int, AssDialogue *> by_id;
	for (auto& line : c->ass->Events)
		by_id.emplace(line.Id, &line);

	std::vector<AssDialogue *> lines;
	lines.reserve(ids.size());
	for (int id : ids) {
		auto it = by_id.find(id);
		if (it == by_id.end())
			throw ToolError(agi::format("There is no line with ID %d. It may have been deleted, or another file opened: get the current lines with list_lines.", id));
		lines.push_back(it->second);
	}
	return lines;
}

void FinishInBackground(std::shared_ptr<Request> const& request, std::function<json::Object ()> function) {
	agi::dispatch::Background().Async([request, function = std::move(function)] {
		json::Object result;
		try {
			result = function();
		}
		catch (std::exception const& e) {
			result = agi::mcp::TextResult(e.what(), true);
		}
		Request::FinishAsync(request, std::move(result));
	});
}

ToolFunction Immediate(json::Object (*function)(Request&)) {
	return [=](std::shared_ptr<Request> const& request) { request->Finish(function(*request)); };
}

void AddImage(json::Object& result, agi::Image const& image) {
	wxImage picture(image.Width(), image.Height(), const_cast<unsigned char *>(image.Data()), true);
	picture.SetOption(wxIMAGE_OPTION_QUALITY, 90);
	wxMemoryOutputStream stream;
	if (!wxJPEGHandler().SaveFile(&picture, stream, false))
		throw agi::InternalError("Could not encode the image");

	std::vector<uint8_t> data(stream.GetSize());
	stream.CopyTo(data.data(), data.size());

	json::Object block;
	block["type"] = "image";
	block["mimeType"] = "image/jpeg";
	block["data"] = agi::Base64(data);
	static_cast<json::Array&>(result["content"]).push_back(std::move(block));
}

void Commit(agi::Context *c, wxString const& description, int type) {
	c->ass->Commit(fmt_tl("%s (AI)", description), type);
}

std::string FieldValue(std::string value) {
	// These would end the field or the line in the file
	std::ranges::replace(value, ',', ';');
	std::ranges::replace_if(value, [](char c) { return c == '\n' || c == '\r'; }, ' ');
	boost::trim(value);
	return value;
}

AsyncVideoProvider& Video(agi::Context *c) {
	if (auto provider = c->project->VideoProvider()) return *provider;
	throw ToolError("No video is open.");
}

int CheckFrame(agi::Context *c, int frame) {
	int count = Video(c).GetFrameCount();
	if (frame < 0 || frame >= count)
		throw ToolError(agi::format("There is no frame %d: the video's frames go from 0 to %d.", frame, count - 1));
	return frame;
}

json::Object JsonResult(json::Object const& data) {
	return agi::mcp::TextResult(agi::json_util::to_line(data));
}

}
