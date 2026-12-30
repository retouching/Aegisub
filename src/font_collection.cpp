// Copyright (c) 2012, Thomas Goyne <plorkyeran@aegisub.org>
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

/// @file font_collection.cpp
/// @brief Collection of the font files a script uses
/// @ingroup font_collector

#include "font_collection.h"

#include "compat.h"
#include "format.h"

#include <libaegisub/exception.h>
#include <libaegisub/format_path.h>

#include <memory>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <wx/wfstream.h>
#include <wx/zipstrm.h>

FontCollection CollectFonts(const AssFile *subs, FontCollectionMode mode, agi::fs::path const& destination, FontCollectorStatusCallback const& status) {
	using Mode = FontCollectionMode;

	FontCollection result;
	try {
		result.paths = FontCollector(status).GetFontPaths(subs);
	}
	catch (agi::EnvironmentError const& err) {
		status(fmt_tl("* An error occurred when enumerating the used fonts: %s.\n", err.GetMessage()), 2);
	}

	if (result.paths.empty()) return result;

	// Copy fonts
	switch (mode) {
		case Mode::CheckFontsOnly:
			return result;
		case Mode::SymlinkToFolder:
			status(_("Symlinking fonts to folder...\n"), 0);
			break;
		case Mode::CopyToScriptFolder:
		case Mode::CopyToFolder:
			status(_("Copying fonts to folder...\n"), 0);
			break;
		case Mode::CopyToZip:
			status(_("Copying fonts to archive...\n"), 0);
			break;
	}

	// Open zip stream if saving to compressed archive
	std::unique_ptr<wxFFileOutputStream> out;
	std::unique_ptr<wxZipOutputStream> zip;
	if (mode == Mode::CopyToZip) {
		try {
			agi::fs::CreateDirectory(destination.parent_path());
		}
		catch (agi::fs::FileSystemError const& e) {
			status(fmt_tl("* Failed to create directory '%s': %s.\n",
				destination.parent_path().wstring(), to_wx(e.GetMessage())), 2);
			return result;
		}

		out = std::make_unique<wxFFileOutputStream>(destination.wstring());
		if (out->IsOk())
			zip = std::make_unique<wxZipOutputStream>(*out);

		if (!out->IsOk() || !zip || !zip->IsOk()) {
			status(fmt_tl("* Failed to open %s.\n", destination), 2);
			return result;
		}
	}

	int64_t total_size = 0;
	result.copied = true;
	for (auto path : result.paths) {
		path.make_preferred();

		int ret = 0;
		total_size += agi::fs::Size(path);

		switch (mode) {
			case Mode::SymlinkToFolder:
			case Mode::CopyToScriptFolder:
			case Mode::CopyToFolder: {
				auto dest = destination/path.filename();
				if (agi::fs::FileExists(dest))
					ret = 2;
#ifndef _WIN32
				else if (mode == Mode::SymlinkToFolder) {
					// returns 0 on success, -1 on error...
					if (symlink(path.c_str(), dest.c_str()))
						ret = 0;
					else
						ret = 3;
				}
#endif
				else {
					try {
						agi::fs::Copy(path, dest);
						ret = true;
					}
					catch (...) {
						ret = false;
					}
				}
			}
			break;

			case Mode::CopyToZip: {
				wxFFileInputStream in(path.wstring());
				if (!in.IsOk())
					ret = false;
				else {
					ret = zip->PutNextEntry(path.filename().wstring());
					zip->Write(in);
				}
			}
			default: break;
		}

		if (ret == 1)
			status(fmt_tl("* Copied %s.\n", path), 1);
		else if (ret == 2)
			status(fmt_tl("* %s already exists on destination.\n", path.filename()), 3);
		else if (ret == 3)
			status(fmt_tl("* Symlinked %s.\n", path), 1);
		else {
			status(fmt_tl("* Failed to copy %s.\n", path), 2);
			result.copied = false;
		}
	}

	if (result.copied)
		status(_("Done. All fonts copied."), 1);
	else
		status(_("Done. Some fonts could not be copied."), 2);

	if (total_size > 32 * 1024 * 1024)
		status(_("\nOver 32 MB of fonts were copied. Some of the fonts may not be loaded by the player if they are all attached to a Matroska file."), 2);

	status("\n", 0);
	return result;
}
