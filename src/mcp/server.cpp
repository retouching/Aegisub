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

/// @file server.cpp
/// @brief MCP server of a window
/// @ingroup mcp

#include "server.h"

#include "modal_guard.h"
#include "request.h"

#include "../compat.h"
#include "../format.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../options.h"
#include "../subs_controller.h"
#include "../version.h"

#include <libaegisub/dispatch.h>
#include <libaegisub/format.h>
#include <libaegisub/log.h>
#include <libaegisub/mcp/local_socket.h>
#include <libaegisub/mcp/tools.h>
#include <libaegisub/mcp/window_server.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <wx/timer.h>
#include <wx/utils.h>

namespace mcp {
namespace {
ToolMap const& Functions() {
	static const auto functions = [] {
		ToolMap tools;
		AddAssetTools(tools);
		AddAudioTools(tools);
		AddBatchTools(tools);
		AddCommandTools(tools);
		AddDrawTools(tools);
		AddEditTools(tools);
		AddFileTools(tools);
		AddOptionTools(tools);
		AddPerspectiveTools(tools);
		AddReadTools(tools);
		AddStyleTools(tools);
		AddTextTools(tools);
		AddTrackTools(tools);
		AddViewTools(tools);
		for (auto const& tool : agi::mcp::Tools()) {
			if (!tool.bridge && !tools.contains(tool.name))
				LOG_E("mcp") << "The tool " << tool.name << " isn't implemented";
		}
		return tools;
	}();
	return functions;
}

/// How long a tool may take. Clients give up after a minute or so.
constexpr std::chrono::seconds TimeLimit(50);

/// An ID which no other window has, see local_socket.h
std::string NewWindowId() {
	static int windows = 0;
	auto id = std::to_string(wxGetProcessId());
	if (++windows > 1)
		id += "-" + std::to_string(windows);
	return id;
}
}

struct Server::Impl final : std::enable_shared_from_this<Impl> {
	using Call = agi::mcp::WindowServer::Call;

	agi::Context *c;
	std::shared_ptr<ModalGuard> guard = ModalGuard::Get();

	/// Calls which wait for the current one to end. A tool may take several
	/// iterations of the event loop, during which new calls can come in.
	std::deque<std::shared_ptr<Call>> queue;
	bool running = false;

	/// Ends calls which take too long, or the ones after would never run
	wxTimer timeout;
	std::weak_ptr<Request> current;

	std::vector<agi::signal::Connection> connections;
	/// Must be destroyed first, as it stops the server's thread
	std::unique_ptr<agi::mcp::WindowServer> server;

	Impl(agi::Context *c) : c(c) {
		timeout.Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
			if (auto request = current.lock())
				request->Fail("This takes long, and Aegisub is still working on it. Call get_status later to see whether it is done: until then, it may tell about an open progress dialog.");
		});
	}

	/// @throws agi::EnvironmentError
	void Start() {
		server = std::make_unique<agi::mcp::WindowServer>(agi::mcp::SocketDirectory(), NewWindowId(), GetAegisubLongVersionString(),
			[weak = weak_from_this()](Call call) {
				agi::dispatch::Main().Async([weak, call = std::make_shared<Call>(std::move(call))] {
					if (auto self = weak.lock()) {
						self->queue.push_back(call);
						self->RunNext();
					}
				});
			},
			[weak = weak_from_this()](size_t clients) {
				agi::dispatch::Main().Async([=] {
					if (auto self = weak.lock()) self->ShowStatus(clients);
				});
			});

		UpdateTitle();
		connections = agi::signal::make_vector({
			c->subsController->AddFileOpenListener(&Impl::UpdateTitle, this),
			c->subsController->AddFileSaveListener(&Impl::UpdateTitle, this),
		});

		auto bar = c->frame->GetStatusBar();
		// The grip to resize the window covers the end of the last field
		int width = std::max(bar->GetTextExtent(_("MCP: connected")).x, bar->GetTextExtent(_("MCP: ready")).x) + c->frame->FromDIP(40);
		const int widths[] = { -1, -1, width };
		bar->SetFieldsCount(3, widths);
		ShowStatus(0);
	}

	~Impl() {
		if (!server) return;
		const int widths[] = { -1, -1 };
		c->frame->GetStatusBar()->SetFieldsCount(2, widths);
	}

	void ShowStatus(size_t clients) {
		c->frame->SetStatusText(clients ? _("MCP: connected") : _("MCP: ready"), 2);
	}

	void UpdateTitle() {
		server->SetTitle(c->subsController->Filename().string());
	}

	void RunNext() {
		while (!running && !queue.empty()) {
			auto call = std::move(queue.front());
			queue.pop_front();
			if (!*call->cancelled) Run(std::move(*call));
		}
	}

	void Run(Call call) {
		auto const& tool = *call.tool;
		auto it = Functions().find(tool.name);
		if (it == Functions().end())
			return call.finish(agi::mcp::TextResult("This Aegisub doesn't have the tool " + tool.name, true));

		// Macros and many dialogs hold on to lines, and assume that nothing
		// else changes the script while they are open
		if (auto dialog = guard->OpenDialog(); dialog && !tool.read_only)
			return call.finish(agi::mcp::TextResult("Aegisub is busy: the dialog \"" + *dialog +
				"\" is open. Nothing was changed. Ask the user to close it, or try again later if it is a progress dialog.", true));

		if (auto expected = agi::mcp::GetArgument<int>(call.arguments, "expected_revision"); expected && *expected != c->subsController->GetRevision())
			return call.finish(agi::mcp::TextResult(agi::format("The script has changed: its revision is now %d instead of %d. "
				"Nothing was done. Get the lines or styles again before changing them.", c->subsController->GetRevision(), *expected), true));

		running = true;
		timeout.StartOnce(std::chrono::milliseconds(TimeLimit).count());
		auto request = std::make_shared<Request>(c, std::move(call), [weak = weak_from_this()] {
			agi::dispatch::Main().Async([=] {
				if (auto self = weak.lock()) {
					self->running = false;
					self->timeout.Stop();
					self->RunNext();
				}
			});
		});

		current = request;
		ModalGuard::Scope scope(*guard, request->dialogs);
		try {
			it->second(request);
		}
		catch (agi::Exception const& e) {
			request->Fail(e.GetMessage());
		}
		catch (std::exception const& e) {
			request->Fail(e.what());
		}
	}
};

Server::Server(agi::Context *context)
: context(context)
, option(OPT_SUB("MCP/Enabled", &Server::Update, this))
{
	Update();
}

Server::~Server() = default;

void Server::Update() {
	bool enabled = OPT_GET("MCP/Enabled")->GetBool();
	if (enabled == !!impl) return;

	impl.reset();
	if (!enabled) return;

	auto starting = std::make_shared<Impl>(context);
	try {
		starting->Start();
		impl = std::move(starting);
	}
	catch (agi::Exception const& e) {
		LOG_E("mcp") << e.GetMessage();
		context->frame->StatusTimeout(fmt_tl("Could not start the MCP server: %s", e.GetMessage()));
	}
}

}
