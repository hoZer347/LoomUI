#pragma once

#include "CodeSyntax.h"
#include "Markdown.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>


namespace Loom::TextLayout
{
	// Words of a run placed on one line.
	struct Piece
	{
		uint32_t begin = 0;
		uint32_t end = 0;
		float x = 0;
		float y = 0;
		Markdown::Marks marks = Markdown::Mark::none;
		Markdown::StringRef link = 0;
		Markdown::StringRef shown = 0;
		// One past the index of the code frame it is in, so zero is none.
		uint32_t frame = 0;
		CodeSyntax::Token token = CodeSyntax::Token::Plain;

		bool operator==(const Piece&) const = default;
	};

	struct Box
	{
		float x = 0;
		float y = 0;
		float width = 0;
		float height = 0;

		bool Contains(
			float pointX,
			float pointY) const
		{
			return pointX >= x
				&& pointX < x + width
				&& pointY >= y
				&& pointY < y + height;
		};

		bool operator==(const Box&) const = default;
	};

	// A code block drawn as a framed embed: a header naming its language with a copy button, and lines that scroll sideways instead of wrapping.
	struct CodeFrame
	{
		uint32_t block = 0;
		Markdown::StringRef language = 0;
		Box outer;
		Box header;
		Box copy;
		// Where the lines show, unscrolled.
		Box body;
		// Under the body when the widest line is wider than it, else empty.
		Box bar;
		// The widest line.
		float content = 0;

		// How far the lines scroll at most.
		float MaxScroll() const { return content > body.width ? content - body.width : 0; };

		// The bar's thumb for a scroll, as wide as the share of the lines that shows.
		Box Thumb(float scroll) const;

		// The scroll that puts the thumb's left edge at x.
		float ScrollAt(float thumbX) const;

		bool operator==(const CodeFrame&) const = default;
	};

	// What a layout draws besides text.
	enum class OrnamentKind : uint8_t
	{
		Bullet,
		// An ordered item's marker, its text the item's number.
		Number,
		Box,
		TickedBox,
		QuoteBar,
		// A horizontal rule, or the line under a level 1 or 2 heading.
		Rule,
		TableHead,
		// A line between table cells, or round the table.
		TableLine,
		// A figure, its text the document string holding its file.
		Figure,
	};

	struct Ornament
	{
		OrnamentKind kind = OrnamentKind::Bullet;
		float x = 0;
		float y = 0;
		float width = 0;
		float height = 0;
		// How deep in lists a bullet is, from 0.
		uint8_t depth = 0;
		// A Number's number, or a Figure's file as a document string.
		uint32_t text = 0;

		bool operator==(const Ornament&) const = default;
	};

	// Where a block starts in a layout.
	struct BlockStart
	{
		uint32_t piece = 0;
		uint32_t ornament = 0;
		uint32_t frame = 0;
		float y = 0;
	};

	// Pieces and ornaments in order of y.
	struct Layout
	{
		std::vector<Piece> pieces;
		std::vector<Ornament> ornaments;
		std::vector<CodeFrame> frames;
		std::vector<BlockStart> starts;
		float height = 0;
	};

	using Measure = std::function<float(std::string_view)>;

	// How far each code frame of a layout is scrolled, by frame index; missing ones are not scrolled.
	using Scrolls = std::span<const float>;

	// How far a frame is scrolled, by its number, one past its index; zero for none or one not in scrolls.
	float ScrollOf(
		Scrolls scrolls,
		uint32_t frame);

	using FigureHeight = std::function<float(std::string_view path, float width)>;

	// Code in frames is measured by codeMeasure, or by measure when that is empty.
	Layout LayOut(
		std::string_view text,
		const Markdown::Document& document,
		float width,
		float lineHeight,
		float indentWidth,
		const Measure& measure,
		const FigureHeight& figureHeight = { },
		const Measure& codeMeasure = { });

	// Lays blocks out again from the one at index from, keeping what is
	// before it, so text growing at its end costs only its last block.
	void Extend(
		Layout& layout,
		std::string_view text,
		const Markdown::Document& document,
		size_t from,
		float width,
		float lineHeight,
		float indentWidth,
		const Measure& measure,
		const FigureHeight& figureHeight = { },
		const Measure& codeMeasure = { });

	// The byte in text nearest a point in the layout.
	size_t OffsetAt(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure = { },
		Scrolls scrolls = { });

	// Whether a point in the layout is on its text.
	bool OnText(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure = { },
		Scrolls scrolls = { });

	// Whether a point in the layout is on a link: the piece under it, or nullptr.
	const Piece* LinkAt(
		const Layout& layout,
		const Markdown::Document& document,
		std::string_view text,
		float x,
		float y,
		float lineHeight,
		const Measure& measure,
		const Measure& codeMeasure = { },
		Scrolls scrolls = { });

	// The bytes a code point starting there takes, for a lead byte.
	size_t CodePointLength(char lead);

	// The byte length of the first visual row of one non-empty line, at least 1.
	using Wrap = std::function<size_t(std::string_view line)>;

	// The rows a text box shows for text: an empty line is one row, as is the
	// one after a trailing newline, and any other takes as many rows as wrap
	// needs to consume it. Empty text is one row.
	int InputLines(std::string_view text, const Wrap& wrap);

	// A caret in a text box: the byte it sits before, and whether it shows at the
	// end of the row that wrapped there, not at the start of the next.
	struct InputCaret
	{
		size_t index = 0;
		bool trailing = false;

		bool operator==(const InputCaret&) const = default;
	};

	enum class RowStep : uint8_t
	{
		Up,
		Down,
	};

	constexpr float own_x = -1;

	// Where a caret goes one row up or down, rows being those InputLines counts:
	// the place on that row nearest goal, the earlier of two equally near. Up
	// from the top row is the start of the text, down from the bottom row its
	// end. A goal of own_x is the caret's own x.
	InputCaret MoveRow(
		std::string_view text,
		InputCaret caret,
		RowStep step,
		const Wrap& wrap,
		const Measure& measure,
		float goal = own_x);
};
