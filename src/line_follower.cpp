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

/// @file line_follower.cpp
/// @brief Make lines move with something in the video
/// @ingroup visual_ts

#include "line_follower.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_style.h"
#include "async_video_provider.h"
#include "auto4_base.h"
#include "include/aegisub/context.h"
#include "override_edit.h"
#include "project.h"

#include <libaegisub/ass/drawing.h>
#include <libaegisub/format.h>
#include <libaegisub/motion/projection.h>
#include <libaegisub/of_type_adaptor.h>
#include <libaegisub/string.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

using agi::ass::Drawing;
using agi::ass::FormatNumber;
using agi::motion::Point;
using agi::motion::Projection;
using agi::motion::Transform;

namespace line_follower {
namespace {
/// Values of tags which apply to text from where they are on
struct State {
	// Percentages, degrees and factors, as in the tags
	double scale_x = 100, scale_y = 100;
	double rotation_x = 0, rotation_y = 0, rotation_z = 0;
	double shear_x = 0, shear_y = 0;
	double border_x = 0, border_y = 0, shadow_x = 0, shadow_y = 0, blur = 0;

	State() = default;
	explicit State(AssStyle const& style)
	: scale_x(style.scalex), scale_y(style.scaley), rotation_z(style.angle)
	, border_x(style.outline_w), border_y(style.outline_w)
	, shadow_x(style.shadow_w), shadow_y(style.shadow_w)
	{
	}

	/// Get what a tag which changes the shape of the text sets
	std::vector<double State::*> Shape(std::string_view name) {
		if (name == "\\fscx") return {&State::scale_x};
		if (name == "\\fscy") return {&State::scale_y};
		if (name == "\\frx") return {&State::rotation_x};
		if (name == "\\fry") return {&State::rotation_y};
		if (name == "\\frz" || name == "\\fr") return {&State::rotation_z};
		if (name == "\\fax") return {&State::shear_x};
		if (name == "\\fay") return {&State::shear_y};
		return {};
	}

	/// Get what a tag which changes what is around the text sets
	std::vector<double State::*> Border(std::string_view name) {
		if (name == "\\bord") return {&State::border_x, &State::border_y};
		if (name == "\\xbord") return {&State::border_x};
		if (name == "\\ybord") return {&State::border_y};
		if (name == "\\shad") return {&State::shadow_x, &State::shadow_y};
		if (name == "\\xshad") return {&State::shadow_x};
		if (name == "\\yshad") return {&State::shadow_y};
		if (name == "\\blur") return {&State::blur};
		return {};
	}

	/// Get this state, part of the way to another one
	State Towards(State const& other, double progress) const {
		State ret;
		for (auto member : {&State::scale_x, &State::scale_y, &State::rotation_x, &State::rotation_y, &State::rotation_z, &State::shear_x,
			&State::shear_y, &State::border_x, &State::border_y, &State::shadow_x, &State::shadow_y, &State::blur})
			ret.*member = this->*member + (other.*member - this->*member) * progress;
		return ret;
	}

	/// Get the tags to go from another state to this one
	/// @param last What this one becomes until the end of an animation
	/// @param last_from What the other one becomes
	/// @param[out] animated Tags to put in a \t for this
	std::string Changes(State const& from, State const& last, State const& last_from, std::string& animated) const {
		std::string ret;
		auto add = [&](const char *name, double State::*value, int decimals = 2) {
			auto text = FormatNumber(this->*value, decimals), later = FormatNumber(last.*value, decimals);
			if (text != FormatNumber(from.*value, decimals) || later != FormatNumber(last_from.*value, decimals)) agi::AppendStr(ret, name, text);
			else return;
			if (text != later) agi::AppendStr(animated, name, later);
		};
		auto add_both = [&](const char *both, const char *x, const char *y, double State::*value_x, double State::*value_y) {
			auto same = [&](State const& state) { return FormatNumber(state.*value_x) == FormatNumber(state.*value_y); };
			if (same(*this) && same(from) && same(last) && same(last_from)) return add(both, value_x);
			add(x, value_x);
			add(y, value_y);
		};
		add("\\fscx", &State::scale_x);
		add("\\fscy", &State::scale_y);
		add("\\frz", &State::rotation_z, 3);
		add("\\frx", &State::rotation_x, 3);
		add("\\fry", &State::rotation_y, 3);
		add("\\fax", &State::shear_x, 5);
		add("\\fay", &State::shear_y, 5);
		add_both("\\bord", "\\xbord", "\\ybord", &State::border_x, &State::border_y);
		add_both("\\shad", "\\xshad", "\\yshad", &State::shadow_x, &State::shadow_y);
		add("\\blur", &State::blur);
		return ret;
	}
};

struct Clip {
	bool inverse = false;
	bool rectangle = false;
	/// In the script's coordinates
	Drawing path;
};

template<typename T>
T Value(AssOverrideTag const& tag, size_t index, T default_value) {
	return tag.Params.size() > index ? tag.Params[index].Get(default_value) : default_value;
}

std::string FormatPoint(Point p) { return FormatNumber(p.x) + "," + FormatNumber(p.y); }

std::string FormatClip(Clip const& clip) {
	std::string value;
	auto bounds = clip.path.GetBounds();
	auto whole = [](double value) { return std::abs(value - std::round(value)) < .01; };
	// Renderers round the coordinates of rectangles
	if (clip.path.IsRectangle() && whole(bounds.left) && whole(bounds.top) && whole(bounds.right) && whole(bounds.bottom))
		value = FormatPoint({bounds.left, bounds.top}) + "," + FormatPoint({bounds.right, bounds.bottom});
	else
		value = clip.path.ToString();
	return agi::Str(clip.inverse ? "\\iclip(" : "\\clip(", value, ")");
}

class Follower {
	agi::Context *c;
	AssDialogue const& line;
	Motion const& motion;
	Options const& options;

	AssStyle style;
	int start, duration;
	int alignment;
	/// From pixels of the video to a unit which is as long in both directions,
	/// and as high as that of the script
	double unit;
	/// From this unit to the script's coordinates
	double stretch;
	double distance;
	/// Top of the line at its original size, relative to its position
	double top = 0;
	/// The same for the left side of drawings
	double left = 0;
	/// About how large all of it is
	double width = 0, height = 0;
	Vector2D from, to, origin;
	int move_start = 0, move_end = 0;
	bool moves = false, bends = false, draws = false, joins = false;
	Point size;
	int rows = 1;

	Point ToUnit(Point p) const { return {p.x / stretch, p.y}; }
	Point ToScript(Point p) const { return {p.x * stretch, p.y}; }

	AssStyle GetStyle(std::string const& name) const {
		auto found = c->ass->GetStyle(name);
		if (!found) found = c->ass->GetStyle(line.Style);
		return found ? *found : AssStyle();
	}

	/// Find how large the line is at its original size
	void Measure() {
		auto blocks = line.ParseTags();
		auto measured = style;
		measured.scalex = measured.scaley = 100;
		double text_width = 0;
		for (auto& block : blocks) {
			if (auto override = dynamic_cast<AssDialogueBlockOverride *>(block.get())) {
				for (auto const& tag : override->Tags) {
					if (tag.Name == "\\fs") measured.fontsize = Value(tag, 0, style.fontsize);
					else if (tag.Name == "\\fn") measured.font = Value(tag, 0, style.font);
					else if (tag.Name == "\\b") measured.bold = Value(tag, 0, static_cast<int>(style.bold)) != 0;
					else if (tag.Name == "\\i") measured.italic = Value(tag, 0, static_cast<int>(style.italic)) != 0;
				}
			}
			else if (auto drawing = dynamic_cast<AssDialogueBlockDrawing *>(block.get())) {
				draws = true;
				auto bounds = Drawing(drawing->text).GetBounds();
				double factor = std::pow(2, 1 - drawing->Scale);
				width += (bounds.right - std::min(bounds.left, 0.)) * factor;
				height = std::max(height, (bounds.bottom - std::min(bounds.top, 0.)) * factor);
			}
			else if (auto plain = dynamic_cast<AssDialogueBlockPlain *>(block.get())) {
				for (size_t i = 0; (i = plain->text.find("\\N", i)) != std::string::npos; i += 2) ++rows;
				double part_width = 0, part_height = 0, descent = 0, leading = 0;
				if (plain->text.empty() || !Automation4::CalculateTextExtents(&measured, plain->text, part_width, part_height, descent, leading)) continue;
				text_width += part_width;
				if (height == 0) height = part_height;
			}
		}
		height *= rows;
		int row = (alignment - 1) / 3, column = (alignment - 1) % 3;
		top = -height * (2 - row) / 2;
		left = -width * column / 2;
		width += text_width;
	}

	/// Get how far a \t is at some time, from 0 to 1
	double Progress(AssOverrideTag const& tag, double time) const {
		int from = Value(tag, 0, 0), to = Value(tag, 1, 0);
		if (to == 0) to = duration;
		if (time < from) return 0;
		if (time >= to) return 1;
		return std::pow((time - from) / (to - from), Value(tag, 2, 1.));
	}

public:
	/// What the text looks like after some tags
	struct Look {
		State state;
		/// What \org is set to, in the unit used here
		std::optional<Point> origin;
	};

	Follower(agi::Context *c, AssDialogue const& line, Motion const& motion, Options const& options)
	: c(c), line(line), motion(motion), options(options)
	, style(GetStyle(line.Style))
	, start(line.Start), duration(line.End - line.Start)
	, alignment(override_edit::GetAlignment(*c->ass, line))
	{
		auto provider = c->project->VideoProvider();
		int width, height, layout_width, layout_height;
		c->ass->GetResolution(width, height);
		c->ass->GetEffectiveLayoutResolution(c, layout_width, layout_height);
		unit = static_cast<double>(height) / provider->GetHeight();
		stretch = static_cast<double>(width) / provider->GetWidth() / unit;
		distance = Projection::CameraDistance * height / layout_height;
		size = {static_cast<double>(width), static_cast<double>(height)};

		moves = override_edit::GetMove(line, from, to, move_start, move_end);
		if (!moves) from = override_edit::GetPosition(*c->ass, line);
		origin = override_edit::GetOrigin(line);
		if (move_start <= 0 && move_end <= 0) {
			move_start = 0;
			move_end = duration;
		}
		Measure();
		// It isn't wide enough to be broken into rows
		joins = options.light && this->width * stretch < size.x / 2;

		if (!options.bend) return;
		auto blocks = line.ParseTags();
		auto drawings = std::ranges::count_if(blocks, [](auto const& block) { return block->GetType() == AssBlockType::DRAWING; });
		auto texts = std::ranges::count_if(blocks, [](auto const& block) { return block->GetType() == AssBlockType::PLAIN && !block->GetText().empty(); });
		bends = drawings == 1 && texts == 0;
	}

	bool Bends() const { return bends; }
	int Rows() const { return rows; }
	/// Is it slow to draw when its size changes?
	bool IsText() const { return !draws; }

	double Time(int frame) const { return c->project->Timecodes().TimeAtFrame(frame) - start; }

	/// Get where the line is before it follows anything
	Point Position(double time) const {
		Point a{from.X(), from.Y()}, b{to.X(), to.Y()};
		if (!moves || time <= move_start) return a;
		if (time >= move_end) return b;
		return a + (b - a) * ((time - move_start) / (move_end - move_start));
	}

	/// Get the text for a frame
	/// @param shift When the line starts, in milliseconds after the original one does
	/// @param[out] position Where the line is
	/// @param position_tag Use this instead of \pos
	/// @param[out] looks Get what it looks like after each block of tags, and leave these tags out
	/// @param first_looks What it looks like when it starts, instead of what it should in this frame
	/// @param last What it looks like in the last frame of an animation
	/// @param times Times of the \t for this
	std::string Text(int frame, int shift, Point& position, std::optional<std::string> const& position_tag = {},
		std::vector<Look> *looks = nullptr, std::vector<Look> const& first_looks = {}, std::vector<Look> const& last = {},
		std::string const& times = "") const {
		double time = std::max(0., Time(frame));
		auto place = Position(time);
		auto pivot = origin ? Point{origin.X(), origin.Y()} : place;
		auto resize = Transform{{unit, 0, 0, 0, unit, 0, 0, 0, 1}};
		auto transform = resize * motion.transforms.at(frame) * resize.Inverse();
		double size = options.scale_borders ? transform.Scale(ToUnit(place)) : 1;
		if (std::abs(size - 1) < .002) size = 1;
		// The tags can then stay as they are
		auto const& m = transform.m;
		bool straight = std::max({std::abs(m[0] - 1), std::abs(m[1]), std::abs(m[3]), std::abs(m[4] - 1), std::abs(m[6]), std::abs(m[7])}) < 1e-9;

		auto bend = [&](Point p) {
			auto it = motion.deformations.find(frame);
			if (it == motion.deformations.end()) return transform(p);
			return it->second(p * (1 / unit)) * unit;
		};

		State original(style), written(style), last_written(style);
		auto next = last.begin();
		std::optional<Clip> clip;
		std::string fade;
		bool first = true;

		// Get what the line has to look like after some tags, apart from what
		// doesn't depend on the text
		auto follow = [&](std::optional<Projection>& placed) {
			State state = original;
			state.border_x *= size;
			state.border_y *= size;
			state.shadow_x *= size;
			state.shadow_y *= size;
			state.blur *= size;
			if (straight) {
				placed.emplace();
				placed->position = transform(ToUnit(place));
				placed->origin = transform(ToUnit(pivot));
				return state;
			}
			Projection projection{
				ToUnit(place), ToUnit(pivot), original.rotation_x, original.rotation_y, original.rotation_z,
				original.scale_x / 100, original.scale_y / 100, original.shear_x, original.shear_y
			};
			placed = Projection::FromTransform(transform * projection.ToTransform(distance, top), distance, top);
			if (!placed) return state;
			state.rotation_x = placed->rotation_x;
			state.rotation_y = placed->rotation_y;
			state.rotation_z = placed->rotation_z;
			state.scale_x = placed->scale_x * 100;
			state.scale_y = placed->scale_y * 100;
			state.shear_x = placed->shear_x;
			state.shear_y = 0;
			return state;
		};

		auto blocks = line.ParseTags();
		if (blocks.front()->GetType() != AssBlockType::OVERRIDE)
			blocks.insert(blocks.begin(), std::make_unique<AssDialogueBlockOverride>());

		// The drawing goes at its top left corner
		std::string path;
		if (bends) {
			State shape = original;
			for (auto block : blocks | agi::of_type<AssDialogueBlockOverride>()) {
				for (auto const& tag : block->Tags) {
					for (auto member : shape.Shape(tag.Name)) shape.*member = Value(tag, 0, original.*member);
				}
			}
			Projection projection{
				ToUnit(place), ToUnit(pivot), shape.rotation_x, shape.rotation_y, shape.rotation_z,
				shape.scale_x / 100, shape.scale_y / 100, shape.shear_x, shape.shear_y
			};
			auto plane = projection.ToTransform(distance, top);
			for (auto block : blocks | agi::of_type<AssDialogueBlockDrawing>()) {
				Drawing drawing(block->text);
				double factor = std::pow(2, 1 - block->Scale);
				drawing.Transform([&](Point p) { return plane(Point{p.x * factor + left, p.y * factor + top}); });
				if (!motion.deformations.empty()) drawing.Subdivide(20);
				drawing.Transform([&](Point p) { return ToScript(bend(p)); });
				auto bounds = drawing.GetBounds();
				position = {bounds.left, bounds.top};
				drawing.Transform([&](Point p) { return Point{(p.x - position.x) / stretch, p.y - position.y} * (1 / factor); });
				path = drawing.ToString();
			}
		}

		std::string text;
		for (auto& block : blocks) {
			if (bends && block->GetType() == AssBlockType::DRAWING) {
				text += path;
				continue;
			}
			auto override = dynamic_cast<AssDialogueBlockOverride *>(block.get());
			if (!override) {
				text += joins && block->GetType() == AssBlockType::PLAIN ? Join(block->GetText()) : block->GetText();
				continue;
			}

			// Tags before the last \r of the block, and after it
			std::string before, after;
			for (auto const& tag : override->Tags) {
				auto shape = original.Shape(tag.Name), border = original.Border(tag.Name);
				if (!shape.empty() || !border.empty()) {
					State defaults(style);
					for (auto member : shape) original.*member = Value(tag, 0, defaults.*member);
					for (auto member : border) original.*member = Value(tag, 0, defaults.*member);
				}
				else if (tag.Name == "\\fs" && Value<std::string>(tag, 0, "").starts_with('c')) {
					// \fsc sets the scale back to that of the style
					original.scale_x = style.scalex;
					original.scale_y = style.scaley;
				}
				else if (tag.Name == "\\r") {
					original = written = last_written = State(GetStyle(Value<std::string>(tag, 0, line.Style)));
					before += after + std::string(tag);
					after.clear();
				}
				else if (tag.Name == "\\t" && tag.Params.size() == 4)
					after += Animation(tag, time, shift, size, original, clip);
				else if (tag.Name == "\\clip" || tag.Name == "\\iclip") {
					if (options.mask) continue;
					if (!options.move_clip) {
						after += tag;
						continue;
					}
					clip.emplace();
					clip->inverse = tag.Name == "\\iclip";
					clip->rectangle = tag.Params.size() == 4;
					if (clip->rectangle)
						clip->path.AddRectangle(Value(tag, 0, 0.), Value(tag, 1, 0.), Value(tag, 2, 0.) - Value(tag, 0, 0.), Value(tag, 3, 0.) - Value(tag, 1, 0.));
					else {
						clip->path = Drawing(Value<std::string>(tag, 1, ""));
						double factor = std::pow(2, 1 - std::max(1, Value(tag, 0, 1)));
						clip->path.Transform([&](Point p) { return p * factor; });
					}
				}
				else if (tag.Name == "\\fad" || tag.Name == "\\fade") {
					if (fade.empty()) fade = Fade(tag, time, shift);
				}
				else if (tag.Name == "\\pos" || tag.Name == "\\move" || tag.Name == "\\org" || (bends && (tag.Name == "\\an" || tag.Name == "\\a")))
					;
				else
					after += tag;
			}

			text += "{";
			std::optional<Point> turns_around;
			std::optional<Projection> placed;
			auto wanted = follow(placed);
			if (first) {
				if (HasKaraoke() && shift != 0) text += agi::format("\\k%d", -shift / 10);
				if (bends) text += "\\an7";
				if (placed && !bends) position = ToScript(placed->position);
				text += position_tag.value_or("\\pos(" + FormatPoint(position) + ")");
				if (placed && !bends) {
					// This is what it is by default
					auto pivot = FormatPoint(ToScript(placed->origin));
					if (pivot != FormatPoint(position)) {
						text += "\\org(" + pivot + ")";
						turns_around = placed->origin;
					}
				}
				first = false;
			}
			if (bends) {
				State flat;
				for (auto member : {&State::border_x, &State::border_y, &State::shadow_x, &State::shadow_y, &State::blur}) flat.*member = wanted.*member;
				wanted = flat;
			}
			if (looks) {
				looks->push_back({wanted, turns_around});
				text += before + after + "}";
				continue;
			}
			if (!first_looks.empty()) wanted = first_looks[next - last.begin()].state;
			auto last_wanted = next == last.end() ? wanted : (next++)->state;
			std::string animated;
			text += before + wanted.Changes(written, last_wanted, last_written, animated) + after;
			if (!animated.empty()) text += "\\t(" + times + "," + animated + ")";
			text += "}";
			written = wanted;
			last_written = last_wanted;
		}

		// These apply to the whole line, and are only known now
		std::string end;
		if (clip) {
			if (bends || !motion.deformations.empty()) clip->path.Subdivide(20);
			clip->path.Transform([&](Point p) { return ToScript(bend(ToUnit(p))); });
			end = FormatClip(*clip);
		}
		else if (options.mask) {
			if (auto it = options.mask->polygons.find(frame); it != options.mask->polygons.end()) {
				Clip shape;
				shape.inverse = !options.mask->inside;
				for (auto polygon : it->second) {
					for (auto& p : polygon) p = ToScript(p * unit);
					// Where they overlap, those in opposite directions would cancel out
					if (agi::motion::Area(polygon) < 0) std::ranges::reverse(polygon);
					shape.path.AddPolygon(polygon);
				}
				end = FormatClip(shape);
			}
		}
		end += fade;
		return text.insert(text.find('}'), end);
	}

	/// Get where the corners of the text are, in the script's coordinates
	std::array<Point, 4> Corners(Look const& look, Point position) const {
		if (bends) return {position, position, position, position};
		auto const& state = look.state;
		position = ToUnit(position);
		auto plane = Projection{
			position, look.origin.value_or(position), state.rotation_x, state.rotation_y, state.rotation_z,
			state.scale_x / 100, state.scale_y / 100, state.shear_x, state.shear_y
		}.ToTransform(distance, top);
		auto corner = [&](double x, double y) { return ToScript(plane(Point{left + x, top + y})); };
		return {corner(0, 0), corner(width, 0), corner(width, height), corner(0, height)};
	}

	/// Could some of it be in the video?
	bool IsVisible(Look const& look, std::array<Point, 4> const& corners) const {
		// Where the points of a drawing go isn't measured, and the size of a
		// text can't be if its font is missing
		if (bends || width <= 0 || height <= 0) return true;
		auto const& state = look.state;
		double around = std::max({state.border_x, state.border_y, 0.}) + std::max(std::abs(state.shadow_x), std::abs(state.shadow_y)) + 3 * state.blur;
		// Other renderers may use other fonts
		double margin = 20 + around + std::hypot(corners[2].x - corners[0].x, corners[2].y - corners[0].y) / 4;
		auto [left, right] = std::ranges::minmax(corners, {}, &Point::x);
		auto [top, bottom] = std::ranges::minmax(corners, {}, &Point::y);
		// This is also true for what is partly behind the camera
		return !(right.x + margin < 0 || bottom.y + margin < 0 || left.x - margin > size.x || top.y - margin > size.y);
	}

private:
	/// Join words with spaces which don't separate them
	static std::string Join(std::string text) {
		for (size_t i = 1; i + 1 < text.size(); ++i) {
			if (text[i] != ' ' || text[i - 1] == ' ' || text[i + 1] == ' ') continue;
			if (i > 1 && text[i - 2] == '\\' && (text[i - 1] == 'N' || text[i - 1] == 'n')) continue;
			if (text[i + 1] == '\\') continue;
			text.replace(i, 1, "\\h");
		}
		return text;
	}

	bool HasKaraoke() const {
		auto blocks = line.ParseTags();
		for (auto block : blocks | agi::of_type<AssDialogueBlockOverride>()) {
			for (auto const& tag : block->Tags) {
				if (tag.Name == "\\k" || tag.Name == "\\K" || tag.Name == "\\kf" || tag.Name == "\\ko") return true;
			}
		}
		return false;
	}

	/// Get what is left of a \t once the shape of the text has been changed
	std::string Animation(AssOverrideTag const& tag, double time, int shift, double size, State& state, std::optional<Clip>& clip) const {
		double progress = Progress(tag, time);
		std::string left;
		for (auto const& animated : tag.Params[3].Get<AssDialogueBlockOverride *>()->Tags) {
			if (options.mask && (animated.Name == "\\clip" || animated.Name == "\\iclip")) continue;
			if (auto shape = state.Shape(animated.Name); !shape.empty()) {
				State defaults(style);
				for (auto member : shape) state.*member += (Value(animated, 0, defaults.*member) - state.*member) * progress;
			}
			else if (auto border = state.Border(animated.Name); !border.empty())
				left += animated.Name + FormatNumber(Value(animated, 0, State(style).*border[0]) * size);
			else if (options.move_clip && (animated.Name == "\\clip" || animated.Name == "\\iclip")) {
				if (animated.Params.size() != 4 || (clip && !clip->rectangle)) continue;
				agi::ass::Bounds bounds{0, 0, 0, 0};
				int width, height;
				c->ass->GetResolution(width, height);
				if (clip)
					bounds = clip->path.GetBounds();
				else {
					bounds.right = width;
					bounds.bottom = height;
				}
				auto blend = [&](double from, size_t index) { return from + (Value(animated, index, 0.) - from) * progress; };
				double x = blend(bounds.left, 0), y = blend(bounds.top, 1);
				clip.emplace();
				clip->inverse = animated.Name == "\\iclip";
				clip->rectangle = true;
				clip->path.AddRectangle(x, y, blend(bounds.right, 2) - x, blend(bounds.bottom, 3) - y);
			}
			else
				left += animated;
		}
		if (left.empty()) return "";

		int from = Value(tag, 0, 0), to = Value(tag, 1, 0);
		if (to == 0) to = duration;
		from -= shift;
		to -= shift;
		// This means the end of the line
		if (to == 0) to = 1;
		double acceleration = Value(tag, 2, 1.);
		return agi::Str("\\t(", std::to_string(from), ",", std::to_string(to), ",",
			acceleration == 1 ? "" : FormatNumber(acceleration, 4) + ",", left, ")");
	}

	std::string Fade(AssOverrideTag const& tag, double time, int shift) const {
		int alpha[] = {255, 0, 255}, times[] = {0, 0, duration, duration};
		if (tag.Name == "\\fad" && tag.Params.size() == 2) {
			times[1] = Value(tag, 0, 0);
			times[2] = duration - Value(tag, 1, 0);
		}
		else if (tag.Params.size() == 7) {
			for (size_t i = 0; i < 3; ++i) alpha[i] = Value(tag, i, 0);
			for (size_t i = 0; i < 4; ++i) times[i] = Value(tag, i + 3, 0);
		}
		if (alpha[1] == 0 && time >= times[1] && time <= times[2]) return "";
		return agi::format("\\fade(%d,%d,%d,%d,%d,%d,%d)", alpha[0], alpha[1], alpha[2], times[0] - shift, times[1] - shift, times[2] - shift, times[3] - shift);
	}
};

/// Where a line has to be in a frame
struct Placed {
	Point position;
	std::vector<Follower::Look> looks;
	/// Corners of the text for each of these
	std::vector<std::array<Point, 4>> corners;

	void Measure(Follower const& follower) {
		for (auto const& look : looks) corners.push_back(follower.Corners(look, position));
	}

	bool IsVisible(Follower const& follower) const {
		for (size_t i = 0; i < looks.size(); ++i) {
			if (follower.IsVisible(looks[i], corners[i])) return true;
		}
		return looks.empty();
	}

	/// Would the tags be the same?
	bool operator==(Placed const& other) const {
		if (FormatPoint(position) != FormatPoint(other.position)) return false;
		for (size_t i = 0; i < looks.size(); ++i) {
			std::string animated;
			auto const& a = looks[i].state;
			if (!a.Changes(a, other.looks[i].state, a, animated).empty()) return false;
		}
		return true;
	}
};

/// Get what a text looks like half of the way through some frames
std::vector<Follower::Look> Halfway(std::vector<Placed> const& run) {
	auto ret = run.front().looks;
	for (size_t i = 0; i < ret.size(); ++i) ret[i].state = ret[i].state.Towards(run.back().looks[i].state, .5);
	return ret;
}

/// Are all the frames close enough to what is between the first and the last?
/// @param begin Time of the first frame, whose number is from
/// @param hold Only the position changes. All the rest is as halfway through.
bool IsStraight(Follower const& follower, std::vector<Placed> const& run, double begin, int from, double tolerance, bool hold) {
	auto const& a = run.front();
	auto const& b = run.back();
	auto const first = hold ? Halfway(run) : a.looks;
	auto const& last = hold ? first : b.looks;
	double length = follower.Time(from + static_cast<int>(run.size()) - 1) - begin;
	for (size_t frame = hold ? 0 : 1; frame + (hold ? 0 : 1) < run.size(); ++frame) {
		auto const& wanted = run[frame];
		double progress = (follower.Time(from + static_cast<int>(frame)) - begin) / length;
		auto position = a.position + (b.position - a.position) * progress;
		for (size_t i = 0; i < wanted.looks.size(); ++i) {
			auto look = first[i];
			look.state = look.state.Towards(last[i].state, progress);
			for (auto member : {&State::border_x, &State::border_y, &State::shadow_x, &State::shadow_y, &State::blur}) {
				if (std::abs(look.state.*member - wanted.looks[i].state.*member) > tolerance) return false;
			}
			auto corners = follower.Corners(look, position);
			for (size_t corner = 0; corner < corners.size(); ++corner) {
				auto d = corners[corner] - wanted.corners[i][corner];
				if (std::hypot(d.x, d.y) > tolerance) return false;
			}
		}
	}
	return true;
}
}

Result Follow(agi::Context *c, AssDialogue const& line, Motion const& motion, Options const& options) {
	auto const& timecodes = c->project->Timecodes();
	int first = timecodes.FrameAtTime(line.Start, agi::vfr::START), last = timecodes.FrameAtTime(line.End, agi::vfr::END);
	Follower follower(c, line, motion, options);
	Result result;

	auto start_of = [&](int frame) { return frame <= first ? static_cast<int>(line.Start) : static_cast<int>(agi::Time(timecodes.TimeAtFrame(frame, agi::vfr::START))); };
	auto end_of = [&](int frame) { return frame >= last ? static_cast<int>(line.End) : static_cast<int>(agi::Time(timecodes.TimeAtFrame(frame, agi::vfr::END))); };

	bool hidden = false;
	auto it = motion.transforms.lower_bound(first);
	auto end = motion.transforms.upper_bound(last);
	while (it != end) {
		int from = it->first, to = from;
		int start = start_of(from), shift = start - line.Start;
		double begin = follower.Time(from);
		std::vector<Placed> run(1);
		// Anything can take the place of the position to compare the rest
		auto text = follower.Text(from, shift, run[0].position, "", &run[0].looks);
		run[0].Measure(follower);
		if (!run[0].IsVisible(follower)) {
			hidden = true;
			++it;
			continue;
		}

		// Go on for as long as everything changes in a straight line. As the
		// track is never quite steady, a frame which is a bit off doesn't end it.
		bool hold = options.light && options.use_move && follower.IsText();
		auto extend = [&] {
			bool still = true;
			int attempts = 0;
			run.resize(1);
			for (it = motion.transforms.upper_bound(from); it != end && it->first == from + static_cast<int>(run.size()); ++it) {
				Placed next;
				if (follower.Text(it->first, shift, next.position, "", &next.looks) != text) break;
				next.Measure(follower);
				if (!next.IsVisible(follower)) break;
				run.push_back(std::move(next));
				still = still && run.back() == run.front();
				if (still || (options.use_move && run.size() <= 1000 && IsStraight(follower, run, begin, from, options.tolerance, hold))) {
					to = it->first;
					attempts = 0;
				}
				else if (!options.use_move || ++attempts == 5) break;
			}
			run.resize(to - from + 1);
		};
		extend();
		if (hold && run.size() == 1) {
			hold = false;
			extend();
		}
		// Any two positions are on a straight line, which tells nothing
		if (!hold && run.size() == 2 && !(run[0] == run[1])) {
			run.pop_back();
			--to;
		}
		it = motion.transforms.upper_bound(to);
		auto const starts_as = hold ? Halfway(run) : run.front().looks;
		auto const& ends_as = hold ? starts_as : run.back().looks;

		auto time = [&](int frame) { return timecodes.TimeAtFrame(frame) - start; };
		auto times = agi::format("%d,%d", std::max(0, time(from)), time(to));
		auto a = FormatPoint(run.front().position), b = FormatPoint(run.back().position);
		auto tag = a == b ? "\\pos(" + a + ")" : "\\move(" + a + "," + b + "," + times + ")";
		auto made = std::make_unique<AssDialogue>(line);
		made->Comment = false;
		made->Start = start;
		made->End = end_of(to);
		Point unused;
		made->Text = follower.Text(from, shift, unused, tag, nullptr, starts_as, ends_as, times);
		if (made->End > made->Start) result.lines.push_back(std::move(made));
	}

	if (hidden && !result.lines.empty())
		result.notes.push_back("There are no lines for the frames in which they would be outside of the video.");
	if (options.mask && line.Text.get().find("clip(") != std::string::npos)
		result.notes.push_back("A line can only have one clip: the one this line had is left out.");
	if (options.bend && !follower.Bends())
		result.notes.push_back("Only a line with a single drawing and no text can bend. This one follows as a whole.");
	if (follower.Rows() > 1 && std::ranges::any_of(result.lines, [](auto const& made) { return made->Text.get().find("\\fax") != std::string::npos; }))
		result.notes.push_back("Renderers shear each row of the text on its own. Put each row in a line of its own for a better result.");
	return result;
}

std::string Place(agi::Context *c, AssDialogue const& line, Transform const& transform) {
	// No line starts before the first frame, so this gives what it starts with
	Motion motion;
	motion.transforms.emplace(0, transform);
	Options options{.move_clip = false};
	Point position;
	return Follower(c, line, motion, options).Text(0, 0, position);
}

}
