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

/// @file tools_text.cpp
/// @brief MCP tools which look at the words and syllables of lines
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../ass_karaoke.h"
#include "../include/aegisub/context.h"
#include "../include/aegisub/spellchecker.h"
#include "../options.h"
#include "../subs_controller.h"

#include <libaegisub/ass/dialogue_parser.h>
#include <libaegisub/format.h>
#include <libaegisub/json.h>
#include <libaegisub/karaoke_matcher.h>
#include <libaegisub/spellchecker.h>
#include <libaegisub/string.h>

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <boost/locale/conversion.hpp>
#include <map>
#include <wx/intl.h>

namespace mcp {
namespace {
/// Uses another language for a while, without the user noticing
class SpellCheckerLanguage {
	agi::OptionValue *option = OPT_SET("Tool/Spell Checker/Language");
	std::string previous = option->GetString();
public:
	explicit SpellCheckerLanguage(std::optional<std::string> const& language) {
		if (language && *language != previous) option->SetString(*language);
	}
	~SpellCheckerLanguage() {
		if (option->GetString() != previous) option->SetString(previous);
	}
	std::string const& Get() const { return option->GetString(); }
};

json::Object CheckSpelling(Request& request) {
	SpellCheckerLanguage language(request.Get<std::string>("language"));
	auto checker = SpellCheckerFactory::GetSpellChecker();
	auto languages = checker ? checker->GetLanguageList() : std::vector<std::string>();
	if (languages.empty())
		throw ToolError("There are no dictionaries. The user can put some in the folder set in the preferences.");
	if (std::ranges::find(languages, language.Get()) == languages.end())
		throw ToolError(agi::format("There is no dictionary for \"%s\". There are: %s.", language.Get(), agi::Join(", ", languages)));

	for (auto const& word : request.Get<std::vector<std::string>>("add_words").value_or(std::vector<std::string>()))
		if (checker->CanAddWord(word)) checker->AddWord(word);
	for (auto const& word : request.Get<std::vector<std::string>>("remove_words").value_or(std::vector<std::string>()))
		if (checker->CanRemoveWord(word)) checker->RemoveWord(word);

	bool comments = request.Get<bool>("comments").value_or(false);
	bool ignore_uppercase = OPT_GET("Tool/Spell Checker/Skip Uppercase")->GetBool();
	auto styles = request.Get<std::vector<std::string>>("styles");

	struct Word {
		bool correct;
		int count = 0;
		std::vector<int> ids;
	};
	std::map<std::string, Word> words;
	std::vector<std::string> misspelled;
	for (auto line : TargetLines(request)) {
		if (line->Comment && !comments) continue;
		if (styles && std::ranges::find(*styles, line->Style.get()) == styles->end()) continue;

		auto const& text = line->Text.get();
		auto tokens = agi::ass::TokenizeDialogueBody(text);
		agi::ass::SplitWords(text, tokens);
		size_t start = 0;
		for (auto const& token : tokens) {
			auto word = text.substr(start, token.length);
			start += token.length;
			if (token.type != agi::ass::DialogueTokenType::WORD) continue;

			auto [it, is_new] = words.try_emplace(word);
			if (is_new) {
				it->second.correct = checker->CheckWord(word) || (ignore_uppercase && word == boost::locale::to_upper(word));
				if (!it->second.correct) misspelled.push_back(word);
			}
			++it->second.count;
			auto& ids = it->second.ids;
			if (ids.size() < 10 && (ids.empty() || ids.back() != line->Id)) ids.push_back(line->Id);
		}
	}

	json::Array list;
	constexpr size_t limit = 100;
	for (auto const& word : misspelled) {
		if (list.size() == limit) break;
		json::Object entry;
		entry["word"] = word;
		entry["count"] = words[word].count;
		json::Array ids, suggestions;
		for (int id : words[word].ids) ids.push_back(id);
		for (auto const& suggestion : checker->GetSuggestions(word)) {
			if (suggestions.size() < 5) suggestions.push_back(suggestion);
		}
		entry["ids"] = std::move(ids);
		entry["suggestions"] = std::move(suggestions);
		list.push_back(std::move(entry));
	}

	json::Object result;
	result["language"] = language.Get();
	result["words_checked"] = static_cast<int>(words.size());
	result["unknown_words"] = static_cast<int>(misspelled.size());
	result["words"] = std::move(list);
	return JsonResult(result);
}

json::Array GetSyllables(std::span<const agi::ass::KaraokeSyllable> syllables) {
	json::Array ret;
	for (auto const& syllable : syllables) ret.push_back(syllable.text);
	return ret;
}

/// Syllables and characters which aren't in a group yet. The matcher has a
/// part of them selected.
std::span<const agi::ass::KaraokeSyllable> RemainingSyllables(agi::KaraokeMatcher const& matcher) {
	auto selected = matcher.CurrentSourceSelection();
	return {selected.data(), selected.size() + matcher.UnmatchedSource().size()};
}

std::string_view RemainingCharacters(agi::KaraokeMatcher const& matcher) {
	auto selected = matcher.CurrentDestinationSelection();
	return {selected.data(), selected.size() + matcher.UnmatchedDestination().size()};
}

/// Group syllables with the characters they are for
/// @return Why it couldn't be done, or nothing
std::string MatchLine(agi::KaraokeMatcher& matcher, json::Array const *groups) {
	auto is_blank = [](std::string_view text) { return boost::trim_copy(std::string(text)).empty(); };

	if (groups) {
		for (json::Object const& group : *groups) {
			int syllables = *agi::mcp::GetArgument<int>(group, "syllables");
			int characters = *agi::mcp::GetArgument<int>(group, "characters");
			while (static_cast<int>(matcher.CurrentSourceSelection().size()) > syllables && matcher.DecreaseSourceMatch()) { }
			while (static_cast<int>(matcher.CurrentSourceSelection().size()) < syllables) {
				if (!matcher.IncreaseSourceMatch()) return "The groups have more syllables than there are.";
			}
			// One character can be several bytes
			while (!matcher.CurrentDestinationSelection().empty() && matcher.DecreaseDestinationMatch()) { }
			for (int i = 0; i < characters; ++i) {
				if (!matcher.IncreaseDestinationMatch()) return "The groups have more characters than there are.";
			}
			matcher.AcceptMatch();
		}
	}
	else {
		while (!RemainingSyllables(matcher).empty()) {
			matcher.AutoMatchJapanese();
			auto syllables = matcher.CurrentSourceSelection();
			bool silent = std::ranges::all_of(syllables, [&](auto const& syllable) { return is_blank(syllable.text); });
			if (matcher.CurrentDestinationSelection().empty() && !silent)
				return "Could not tell which characters come next. Give the groups of this line.";
			if (!matcher.AcceptMatch()) break;
		}
	}
	if (!RemainingSyllables(matcher).empty()) return "Some syllables are left.";
	if (!is_blank(RemainingCharacters(matcher))) return "Some characters are left.";
	return "";
}

json::Object MatchKaraoke(Request& request) {
	auto c = request.c;
	struct Pair {
		AssDialogue *source, *target;
		json::Array const *groups;
	};
	std::vector<Pair> pairs;
	auto source_style = request.Get<std::string>("source_style");
	auto target_style = request.Get<std::string>("target_style");
	if (auto list = agi::json_util::find(request.Arguments(), "pairs")) {
		if (source_style || target_style) throw ToolError("Give either pairs or styles, not both.");
		for (json::Object const& pair : static_cast<json::Array const&>(*list)) {
			auto groups = agi::json_util::find(pair, "groups");
			pairs.push_back({
				request.FindLine(*agi::mcp::GetArgument<int>(pair, "source_id")),
				request.FindLine(*agi::mcp::GetArgument<int>(pair, "target_id")),
				groups ? &static_cast<json::Array const&>(*groups) : nullptr
			});
		}
	}
	else {
		if (!source_style || !target_style) throw ToolError("Give pairs, or both source_style and target_style.");
		std::vector<AssDialogue *> sources, targets;
		for (auto& line : c->ass->Events) {
			if (line.Text.get().empty()) continue;
			if (line.Style.get() == *source_style) sources.push_back(&line);
			if (line.Style.get() == *target_style) targets.push_back(&line);
		}
		if (sources.size() != targets.size() || sources.empty() || *source_style == *target_style)
			throw ToolError(agi::format("There are %d lines with the source style and %d with the target style, so they can't be paired: use pairs.",
				sources.size(), targets.size()));
		for (size_t i = 0; i < sources.size(); ++i) pairs.push_back({sources[i], targets[i], nullptr});
	}

	json::Array matched, unmatched;
	bool changed = false;
	agi::KaraokeMatcher matcher;
	for (auto const& [source, target, groups] : pairs) {
		json::Object entry;
		entry["source_id"] = source->Id;
		entry["target_id"] = target->Id;

		matcher.SetInputData(ParseKaraokeSyllables(source), target->GetStrippedText());
		auto error = MatchLine(matcher, groups);

		json::Array list;
		for (auto const& group : matcher.MatchedGroups()) {
			json::Object item;
			item["syllables"] = GetSyllables(group.src);
			item["characters"] = std::string(group.dst);
			list.push_back(std::move(item));
		}
		entry["groups"] = std::move(list);

		if (error.empty()) {
			target->Text = matcher.GetOutputLine();
			changed = true;
			matched.push_back(std::move(entry));
		}
		else {
			entry["error"] = error;
			entry["remaining_syllables"] = GetSyllables(RemainingSyllables(matcher));
			entry["remaining_characters"] = std::string(RemainingCharacters(matcher));
			unmatched.push_back(std::move(entry));
		}
	}
	if (changed) Commit(c, _("kanji timing"), AssFile::COMMIT_DIAG_TEXT);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["changed"] = std::move(matched);
	if (!unmatched.empty()) result["not_changed"] = std::move(unmatched);
	return JsonResult(result);
}
}

void AddTextTools(ToolMap& tools) {
	tools["check_spelling"] = Immediate(CheckSpelling);
	tools["match_karaoke"] = Immediate(MatchKaraoke);
}

}
