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

/// @file tools_assets.cpp
/// @brief MCP tools for fonts, attached files and catalogs of styles
/// @ingroup mcp

#include "describe.h"
#include "request.h"

#include "../ass_attachment.h"
#include "../ass_file.h"
#include "../ass_style.h"
#include "../ass_style_storage.h"
#include "../charset_detect.h"
#include "../compat.h"
#include "../font_collection.h"
#include "../include/aegisub/context.h"
#include "../options.h"
#include "../subs_controller.h"
#include "../subtitle_format.h"

#include <libaegisub/format.h>
#include <libaegisub/fs.h>
#include <libaegisub/json.h>
#include <libaegisub/path.h>
#include <libaegisub/string.h>
#include <libaegisub/vfr.h>

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <wx/filename.h>

namespace mcp {
namespace {
json::Array ToArray(std::vector<std::string> const& strings) {
	json::Array array;
	for (auto const& string : strings) array.push_back(string);
	return array;
}

void CollectScriptFonts(std::shared_ptr<Request> const& request) {
	auto mode = FontCollectionMode::CheckFontsOnly;
	agi::fs::path destination;
	bool to_zip = request->Get<std::string>("zip").has_value();
	if (request->Get<std::string>("folder")) {
		if (to_zip) throw ToolError("Give either folder or zip, not both.");
		mode = FontCollectionMode::CopyToFolder;
		destination = GetPath(*request, "folder");
		if (agi::fs::FileExists(destination)) throw ToolError("This folder is a file.");
	}
	else if (to_zip) {
		mode = FontCollectionMode::CopyToZip;
		destination = GetPath(*request, "zip");
		if (!agi::fs::HasExtension(destination, "zip")) throw ToolError("The path of the archive must end in .zip.");
		if (agi::fs::DirectoryExists(destination)) throw ToolError("There is a directory with this name.");
		if (agi::fs::Exists(destination) && !request->Get<bool>("overwrite").value_or(false))
			throw ToolError("The archive already exists. Set overwrite to replace it, if this is what the user wants.");
	}

	auto subs = std::make_shared<AssFile>(*request->c->ass);
	FinishInBackground(request, [=] {
		if (mode == FontCollectionMode::CopyToFolder) agi::fs::CreateDirectory(destination);

		std::string problems;
		auto fonts = CollectFonts(subs.get(), mode, destination, [&](wxString const& text, int style) {
			if (style >= 2) problems += from_wx(text);
		});

		json::Object result;
		json::Array paths;
		for (auto const& path : fonts.paths) paths.push_back(path.string());
		result["fonts"] = std::move(paths);
		if (mode != FontCollectionMode::CheckFontsOnly) result["copied"] = fonts.copied;
		boost::trim(problems);
		if (!problems.empty()) result["problems"] = problems;
		return JsonResult(result);
	});
}

/// Is this the name of a font or picture? Scripts come from anywhere, so
/// nothing else is worth attaching or extracting.
bool IsAsset(agi::fs::path const& path) {
	auto extension = boost::to_lower_copy(path.extension().string());
	auto const extensions = {".ttf", ".ttc", ".otf", ".pfb", ".bmp", ".gif", ".ico", ".jpg", ".jpeg", ".png", ".wmf"};
	return std::ranges::find(extensions, extension) != extensions.end();
}

json::Object ManageAttachments(Request& request) {
	auto c = request.c;
	auto& attachments = c->ass->Attachments;
	auto action = *request.Get<std::string>("action");
	auto names = request.Get<std::vector<std::string>>("names").value_or(std::vector<std::string>());
	auto find = [&](std::string const& name) {
		auto it = std::ranges::find_if(attachments, [&](AssAttachment const& attachment) { return attachment.GetFileName() == name; });
		if (it == attachments.end()) throw ToolError(agi::format("There is no attachment named \"%s\".", name));
		return it;
	};

	json::Object result;
	if (action == "add") {
		auto paths = request.Get<std::vector<std::string>>("paths").value_or(std::vector<std::string>());
		if (paths.empty()) throw ToolError("Give the files to attach in paths.");
		for (auto const& path : paths) {
			if (!agi::fs::path(path).is_absolute()) throw ToolError("The paths must be absolute.");
			if (!agi::fs::FileExists(path)) throw ToolError(agi::format("There is no file named \"%s\".", path));
			if (!IsAsset(path)) throw ToolError(agi::format("\"%s\" is neither a font nor a picture.", path));
		}
		auto count = attachments.size();
		try {
			for (auto const& path : paths) c->ass->InsertAttachment(path);
		}
		catch (...) {
			attachments.erase(attachments.begin() + count, attachments.end());
			throw;
		}
		Commit(c, _("attach font file"), AssFile::COMMIT_ATTACHMENT);
	}
	else if (action == "delete") {
		if (names.empty()) throw ToolError("Give the names of the attachments to delete.");
		for (auto const& name : names) find(name);
		for (auto const& name : names) {
			// In case it was given twice
			std::erase_if(attachments, [&](AssAttachment const& attachment) { return attachment.GetFileName() == name; });
		}
		Commit(c, _("remove attachment"), AssFile::COMMIT_ATTACHMENT);
	}
	else {
		if (names.size() != 1) throw ToolError("Give the name of a single attachment to extract.");
		if (!request.Get<std::string>("path")) throw ToolError("Tell where to extract it to with path.");
		auto attachment = find(names[0]);
		auto path = GetOutputPath(request);
		if (!IsAsset(path) || !boost::iequals(path.extension().string(), agi::fs::path(names[0]).extension().string()))
			throw ToolError("Only fonts and pictures can be extracted, to a file with the same extension.");
		attachment->Extract(path);
		result["path"] = path.string();
	}

	json::Array list;
	for (auto const& attachment : attachments) list.push_back(attachment.GetFileName());
	result["revision"] = c->subsController->GetRevision();
	result["attachments"] = std::move(list);
	return JsonResult(result);
}

/// Get the styles of a subtitle file
std::vector<AssStyle> ReadStyles(agi::fs::path const& path) {
	if (!agi::fs::FileExists(path)) throw ToolError("There is no such file.");
	auto encoding = CharSetDetect::GetEncoding(path);
	auto format = SubtitleFormat::GetReader(path, encoding.c_str());
	if (!format) throw ToolError("This isn't a subtitle file which can be read.");
	AssFile file;
	format->ReadFile(&file, path, 0, encoding.c_str());

	std::vector<AssStyle> styles;
	for (auto const& style : file.Styles) styles.push_back(style);
	return styles;
}

json::Object ManageStyleCatalog(Request& request) {
	auto c = request.c;
	auto action = *request.Get<std::string>("action");
	auto catalog = request.Get<std::string>("catalog");
	auto names = request.Get<std::vector<std::string>>("names").value_or(std::vector<std::string>());
	bool overwrite = request.Get<bool>("overwrite").value_or(false);
	json::Object result;

	if (action == "list" && !catalog) {
		json::Array catalogs;
		for (auto const& name : AssStyleStorage::GetCatalogs()) {
			AssStyleStorage storage;
			storage.LoadCatalog(name);
			json::Object entry;
			entry["name"] = name;
			entry["styles"] = ToArray(storage.GetNames());
			catalogs.push_back(std::move(entry));
		}
		result["catalogs"] = std::move(catalogs);
		return JsonResult(result);
	}

	AssStyleStorage storage;
	auto file = request.Get<std::string>("from_file");
	if (file) {
		if (catalog || action != "copy_to_script") throw ToolError("from_file is for copy_to_script, instead of a catalog.");
	}
	else {
		if (!catalog) throw ToolError("Give the name of a catalog.");
		if (catalog->empty() || to_wx(*catalog).find_first_of(wxFileName::GetForbiddenChars(wxPATH_DOS)) != wxString::npos)
			throw ToolError("This can't be the name of a catalog.");
		if (action != "copy_to_catalog" && !AssStyleStorage::CatalogExists(*catalog))
			throw ToolError(agi::format("There is no catalog named \"%s\". There are: %s.", *catalog, agi::Join(", ", AssStyleStorage::GetCatalogs())));
		storage.LoadCatalog(*catalog);
	}

	auto check = [&](auto const& find) {
		for (auto const& name : names) {
			if (!find(name)) throw ToolError(agi::format("There is no style named \"%s\" there.", name));
		}
	};
	auto check_existing = [&](auto const& find, std::vector<std::string> const& copied) {
		if (overwrite) return;
		for (auto const& name : copied) {
			if (find(name)) throw ToolError(agi::format("There is already a style named \"%s\". Nothing was copied. Set overwrite to replace such styles.", name));
		}
	};

	if (action == "copy_to_script") {
		if (file) {
			for (auto const& style : ReadStyles(GetPath(request, "from_file")))
				storage.push_back(std::make_unique<AssStyle>(style));
		}
		check([&](std::string const& name) { return storage.GetStyle(name); });
		if (names.empty()) names = storage.GetNames();
		if (names.empty()) throw ToolError("There are no styles to copy.");
		check_existing([&](std::string const& name) { return c->ass->GetStyle(name); }, names);
		for (auto const& name : names) {
			auto source = storage.GetStyle(name);
			if (auto style = c->ass->GetStyle(name))
				*style = *source;
			else
				c->ass->Styles.push_back(*new AssStyle(*source));
		}
		Commit(c, _("style copy"), AssFile::COMMIT_STYLES);
		result["copied"] = ToArray(names);
		result["revision"] = c->subsController->GetRevision();
	}
	else if (action == "copy_to_catalog") {
		check([&](std::string const& name) { return c->ass->GetStyle(name); });
		if (names.empty()) names = c->ass->GetStyles();
		check_existing([&](std::string const& name) { return storage.GetStyle(name); }, names);
		for (auto const& name : names) {
			auto source = c->ass->GetStyle(name);
			if (auto style = storage.GetStyle(name))
				*style = *source;
			else
				storage.push_back(std::make_unique<AssStyle>(*source));
		}
		storage.Save();
		result["copied"] = ToArray(names);
	}
	else if (action == "delete_styles") {
		if (names.empty()) throw ToolError("Give the names of the styles to delete from the catalog.");
		check([&](std::string const& name) { return storage.GetStyle(name); });
		for (size_t i = storage.size(); i-- > 0; ) {
			if (std::ranges::any_of(names, [&](std::string const& name) { return boost::iequals(name, storage[i]->name); }))
				storage.Delete(i);
		}
		storage.Save();
	}
	else if (action == "delete_catalog") {
		agi::fs::Remove(config::path->Decode("?user/catalog/" + *catalog + ".sty"));
		return JsonResult(result);
	}

	if (action != "copy_to_script") {
		json::Array styles;
		for (auto const& style : storage) styles.push_back(DescribeStyle(*style));
		result["styles"] = std::move(styles);
	}
	return JsonResult(result);
}
}

void AddAssetTools(ToolMap& tools) {
	tools["collect_fonts"] = CollectScriptFonts;
	tools["manage_attachments"] = Immediate(ManageAttachments);
	tools["manage_style_catalog"] = Immediate(ManageStyleCatalog);
}

}
