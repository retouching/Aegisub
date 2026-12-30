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

/// @file modal_guard.cpp
/// @brief Handling of modal dialogs for MCP tools
/// @ingroup mcp

#include "modal_guard.h"

#include "../compat.h"
#include "../dialog_progress.h"

#include <algorithm>
#include <cstdlib>
#include <wx/choicdlg.h>
#include <wx/listbox.h>
#include <wx/msgdlg.h>

namespace mcp {
namespace {
/// Get the first number of a text, such as 2 for "Track 02: aac"
std::optional<int> FirstNumber(std::string const& text) {
	auto start = text.find_first_of("0123456789");
	if (start == std::string::npos) return {};
	return std::atoi(text.c_str() + start);
}
}

ModalGuard::ModalGuard() { Register(); }

std::shared_ptr<ModalGuard> ModalGuard::Get() {
	static std::weak_ptr<ModalGuard> instance;
	auto guard = instance.lock();
	if (!guard) {
		guard.reset(new ModalGuard);
		instance = guard;
	}
	return guard;
}

int ModalGuard::Enter(wxDialog *dialog) {
	if (!answered || dynamic_cast<DialogProgress *>(dialog)) {
		open.push_back(dialog);
		return wxID_NONE;
	}

	// The answer which changes the least
	int answer = wxID_CANCEL;
	AnsweredDialog entry{from_wx(dialog->GetTitle()), "", "Cancel"};
	if (auto box = dynamic_cast<wxMessageDialogBase *>(dialog)) {
		entry.message = from_wx(box->GetMessage());
		auto style = box->GetMessageDialogStyle();
		if (style & wxCANCEL)
			;
		else if (style & wxNO) {
			answer = wxID_NO;
			entry.answer = "No";
		}
		else {
			answer = wxID_OK;
			entry.answer = "OK";
		}
	}
	else if (auto list = dynamic_cast<wxSingleChoiceDialog *>(dialog)) {
		for (auto child : list->GetChildren()) {
			auto box = dynamic_cast<wxListBox *>(child);
			if (!box) continue;
			for (auto const& choice : box->GetStrings()) entry.choices.push_back(from_wx(choice));
		}
		auto it = std::ranges::find_if(entry.choices, [&](auto const& choice) { return number && FirstNumber(choice) == number; });
		if (it != entry.choices.end()) {
			list->SetSelection(static_cast<int>(it - entry.choices.begin()));
			answer = wxID_OK;
			entry.answer = *it;
		}
	}
	answered->push_back(std::move(entry));
	return answer;
}

void ModalGuard::Exit(wxDialog *dialog) {
	std::erase(open, dialog);
}

std::optional<std::string> ModalGuard::OpenDialog() const {
	if (open.empty()) return {};
	return from_wx(open.back()->GetTitle());
}

namespace {
/// Keeps what would be shown to the user
class Log final : public wxLog {
	std::vector<AnsweredDialog>& messages;
	wxLog *previous;

	void DoLogRecord(wxLogLevel level, wxString const& message, wxLogRecordInfo const& info) override {
		if (level <= wxLOG_Warning)
			messages.push_back({level == wxLOG_Warning ? "Warning" : "Error", from_wx(message), ""});
		else if (previous)
			previous->LogRecord(level, message, info);
	}
public:
	Log(std::vector<AnsweredDialog>& messages, wxLog *previous) : messages(messages), previous(previous) { }
};
}

ModalGuard::Scope::Scope(ModalGuard& guard, std::vector<AnsweredDialog>& answered)
: guard(guard)
, previous(guard.answered)
{
	guard.answered = &answered;
	// Show what was logged before
	wxLog::FlushActive();
	previous_log = wxLog::SetActiveTarget(nullptr);
	log = std::make_unique<Log>(answered, previous_log);
	wxLog::SetActiveTarget(log.get());
}

ModalGuard::Scope::~Scope() {
	guard.answered = previous;
	guard.number.reset();
	// Get what other threads have logged too
	wxLog::FlushActive();
	wxLog::SetActiveTarget(previous_log);
}

}
