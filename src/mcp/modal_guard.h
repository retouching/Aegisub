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

/// @file modal_guard.h
/// @see modal_guard.cpp
/// @ingroup mcp

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <wx/log.h>
#include <wx/modalhook.h>

namespace mcp {

/// A dialog which was answered instead of being shown
struct AnsweredDialog {
	std::string title;
	std::string message;
	std::string answer;
	/// What it asked to choose from
	std::vector<std::string> choices = {};
};

/// Keeps track of the open modal dialogs, and answers those which come up
/// while a tool is running, as there may be nobody to do so.
///
/// Progress dialogs are the exception: they close by themselves.
class ModalGuard final : wxModalDialogHook {
	std::vector<wxDialog *> open;
	std::vector<AnsweredDialog> *answered = nullptr;
	std::optional<int> number;

	int Enter(wxDialog *dialog) override;
	void Exit(wxDialog *dialog) override;

	ModalGuard();
public:
	/// All windows share a guard, since modal dialogs block all of them
	static std::shared_ptr<ModalGuard> Get();

	/// Title of the modal dialog in front, if there is one
	std::optional<std::string> OpenDialog() const;

	/// Choose what has this number in the lists which come up, such as those of
	/// the tracks of a file, until the end of the current Scope
	void Choose(std::optional<int> number) { this->number = number; }

	/// Answers dialogs for as long as it exists
	class Scope {
		ModalGuard& guard;
		std::vector<AnsweredDialog> *previous;
		/// Errors and warnings would be shown in a dialog later otherwise
		std::unique_ptr<wxLog> log;
		wxLog *previous_log;
	public:
		/// @param answered Where to add the answered dialogs
		Scope(ModalGuard& guard, std::vector<AnsweredDialog>& answered);
		~Scope();
	};
};

}
