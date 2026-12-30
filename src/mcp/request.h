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

/// @file request.h
/// @brief A tool call being executed by Aegisub
/// @ingroup mcp

#pragma once

#include "modal_guard.h"

#include <libaegisub/exception.h>
#include <libaegisub/fs.h>
#include <libaegisub/mcp/tools.h>
#include <libaegisub/mcp/window_server.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class AssDialogue;
class AsyncVideoProvider;
class wxString;
namespace agi { class Image; struct Context; }

namespace mcp {

/// Something the model did wrong or has to know, rather than a bug
DEFINE_EXCEPTION(ToolError, agi::Exception);

/// A tool call being executed. Must only be used from the main thread.
class Request {
	agi::mcp::WindowServer::Call call;
	std::function<void ()> on_finish;

	void Send(json::Object result);
public:
	agi::Context *const c;

	/// Dialogs which came up and were answered. They are added to the result.
	std::vector<AnsweredDialog> dialogs;

	Request(agi::Context *c, agi::mcp::WindowServer::Call call, std::function<void ()> on_finish);

	agi::mcp::Tool const& Tool() const { return *call.tool; }

	/// Get an argument, or nothing if the call doesn't have it
	template<typename T>
	std::optional<T> Get(std::string_view name) const { return agi::mcp::GetArgument<T>(call.arguments, name); }

	json::Object const& Arguments() const { return call.arguments; }

	/// Is there nobody waiting for the result any longer?
	bool IsCancelled() const { return *call.cancelled; }

	void Progress(double done, std::optional<double> total, std::string message) { call.progress(done, total, std::move(message)); }

	/// End the call. Does nothing if it has already ended.
	void Finish(json::Object result);
	/// End the call from another thread
	static void FinishAsync(std::shared_ptr<Request> request, json::Object result);
	/// End the call with an error for the model
	void Fail(std::string message);

	/// Get the lines with the given IDs, in the same order
	/// @throws ToolError if there is no such line
	std::vector<AssDialogue *> FindLines(std::vector<int> const& ids) const;
	AssDialogue *FindLine(int id) const { return FindLines({id}).front(); }
};

/// Implementation of a tool. It must end the request, right away or later.
using ToolFunction = std::function<void (std::shared_ptr<Request> const&)>;
using ToolMap = std::map<std::string, ToolFunction, std::less<>>;

/// Make a tool from a function which returns the result
ToolFunction Immediate(json::Object (*function)(Request&));

/// Run a function in the background and end the request with what it returns
void FinishInBackground(std::shared_ptr<Request> const& request, std::function<json::Object ()> function);

/// Get the open video
/// @throws ToolError if there is none
AsyncVideoProvider& Video(agi::Context *c);

/// Check that the video has a frame, and return its number
/// @throws ToolError if it doesn't
int CheckFrame(agi::Context *c, int frame);

/// Build a result from JSON data
json::Object JsonResult(json::Object const& data);

/// Commit a change made by a tool, marked as such in the undo history
void Commit(agi::Context *c, wxString const& description, int type);

/// Turn text from a client into what a field of an ASS entry can hold
std::string FieldValue(std::string value);

/// Add an image to a result. Can be called from any thread.
void AddImage(json::Object& result, agi::Image const& image);

/// Get the absolute path in an argument
agi::fs::path GetPath(Request const& request, std::string_view argument = "path");

/// Get the path of a file to write, from the arguments path and overwrite
/// @throws ToolError if the file exists and mustn't be replaced
agi::fs::path GetOutputPath(Request const& request);

void AddAudioTools(ToolMap& tools);
void AddAssetTools(ToolMap& tools);
void AddBatchTools(ToolMap& tools);
void AddCommandTools(ToolMap& tools);
void AddDrawTools(ToolMap& tools);
void AddEditTools(ToolMap& tools);
void AddFileTools(ToolMap& tools);
void AddOptionTools(ToolMap& tools);
void AddPerspectiveTools(ToolMap& tools);
void AddReadTools(ToolMap& tools);
void AddStyleTools(ToolMap& tools);
void AddTextTools(ToolMap& tools);
void AddTrackTools(ToolMap& tools);
void AddViewTools(ToolMap& tools);

}
